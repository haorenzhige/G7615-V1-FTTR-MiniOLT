// SPDX-License-Identifier: GPL-2.0
// RAM-only staged UX3326 calibration write for G7615 V1.
//
// Stage A writes the factory 40-byte static block except the APC/laser control
// pair 0x08/0x09, verifies readback and checks DDM while the original
// 0x08/0x09=0 remains untouched. Stage B writes 0x08/0x09 only if Stage A is
// stable; any sign of unexpected bias/optical power immediately restores the
// complete original register block. The source of every written byte is the
// CRC-validated 1344-byte per-unit factory calibration blob.
#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define ADDR 0x60
#define CAL_SIZE 1344
#define BLOCK 0x28

static uint32_t crc32_le(const uint8_t *buf, size_t len)
{
	uint32_t crc = 0xffffffffU;

	for (size_t i = 0; i < len; i++) {
		crc ^= buf[i];
		for (int b = 0; b < 8; b++)
			crc = (crc >> 1) ^ ((crc & 1U) ? 0xedb88320U : 0U);
	}
	return ~crc;
}

static double rd_double(const uint8_t *p)
{
	double v;

	memcpy(&v, p, sizeof(v));
	return v;
}

static int rd_reg(int fd, uint8_t reg, uint8_t *val)
{
	struct i2c_msg msgs[2];
	struct i2c_rdwr_ioctl_data x;
	int r;

	memset(msgs, 0, sizeof(msgs));
	msgs[0].addr = ADDR;
	msgs[0].flags = 0;
	msgs[0].len = 1;
	msgs[0].buf = &reg;
	msgs[1].addr = ADDR;
	msgs[1].flags = I2C_M_RD;
	msgs[1].len = 1;
	msgs[1].buf = val;
	x.msgs = msgs;
	x.nmsgs = 2;
	r = ioctl(fd, I2C_RDWR, &x);
	if (r < 0)
		return -errno;
	return r == 2 ? 0 : -EIO;
}

static int wr_reg(int fd, uint8_t reg, uint8_t val)
{
	uint8_t buf[2] = { reg, val };
	struct i2c_msg msg = { .addr = ADDR, .flags = 0, .len = 2, .buf = buf };
	struct i2c_rdwr_ioctl_data x = { .msgs = &msg, .nmsgs = 1 };
	int r;

	r = ioctl(fd, I2C_RDWR, &x);
	if (r < 0)
		return -errno;
	return r == 1 ? 0 : -EIO;
}

static void dump_block(const char *tag, const uint8_t *b)
{
	printf("%s\n", tag);
	for (int r = 0; r < BLOCK; r += 8) {
		printf("  %02x:", r);
		for (int c = 0; c < 8; c++)
			printf(" %02x", b[r + c]);
		printf("\n");
	}
}

struct ddm {
	int rc;
	uint16_t raw_t, raw_v, raw_b, raw_p;
	double temp_c, vcc_v, bias_ma, txp_dbm;
};

static struct ddm read_ddm(int fd, const uint8_t *cal)
{
	struct ddm d;
	uint8_t b[8];
	double bias_slope = rd_double(&cal[0x4d8]);
	double bias_off = rd_double(&cal[0x4e0]);
	double temp_slope = rd_double(&cal[0x4e8]);
	double temp_off = rd_double(&cal[0x4f0]);
	double volt_slope = rd_double(&cal[0x4f8]);
	double volt_off = rd_double(&cal[0x500]);
	double txp_slope = rd_double(&cal[0x508]);
	double txp_off = rd_double(&cal[0x510]);
	double p;

	memset(&d, 0, sizeof(d));
	for (int i = 0; i < 8; i++) {
		int r = rd_reg(fd, (uint8_t)(0x2e + i), &b[i]);
		if (r) {
			d.rc = r;
			return d;
		}
	}
	d.raw_t = ((uint16_t)b[0] << 8) | b[1];
	d.raw_v = ((uint16_t)b[2] << 8) | b[3];
	d.raw_b = ((uint16_t)b[4] << 8) | b[5];
	d.raw_p = ((uint16_t)b[6] << 8) | b[7];
	d.temp_c = ((double)d.raw_t * temp_slope + temp_off) / 256.0;
	d.vcc_v = ((double)d.raw_v * volt_slope + volt_off) / 10000.0;
	d.bias_ma = ((double)d.raw_b * bias_slope + bias_off) / 500.0;
	p = (double)d.raw_p * txp_slope + txp_off;
	d.txp_dbm = p <= 0.5 ? -40.0 : 10.0 * log10(p * 1.0e-4);
	return d;
}

static void print_ddm(const char *prefix, const struct ddm *d)
{
	printf("%s rc=%d temp=%.3fC vcc=%.4fV bias=%.3f mA txp=%.3f dBm raw=%04x/%04x/%04x/%04x\n",
	       prefix, d->rc, d->temp_c, d->vcc_v, d->bias_ma, d->txp_dbm,
	       d->raw_t, d->raw_v, d->raw_b, d->raw_p);
}

static int ddm_sane(const struct ddm *d, int stage)
{
	if (d->rc)
		return 0;
	if (!(d->temp_c > -10.0 && d->temp_c < 70.0))
		return 0;
	if (!(d->vcc_v > 2.9 && d->vcc_v < 3.6))
		return 0;
	/* Before TX is deliberately enabled, a real bias/optical output is not expected. */
	if (d->bias_ma > 1.0 || d->txp_dbm > -35.0)
		return 0;
	return stage >= 0;
}

static int write_and_verify(int fd, const uint8_t *want, const uint8_t *orig,
			    int skip_apc)
{
	for (int r = 0; r < BLOCK; r++) {
		uint8_t cur = 0, back = 0;
		int rc;

		if (skip_apc && (r == 0x08 || r == 0x09))
			continue;
		rc = rd_reg(fd, (uint8_t)r, &cur);
		if (rc)
			return rc;
		if (cur == want[r])
			continue;
		rc = wr_reg(fd, (uint8_t)r, want[r]);
		printf("WRITE reg 0x%02x: %02x -> %02x rc=%d\n", r, orig[r], want[r], rc);
		if (rc)
			return rc;
		usleep(1000);
		rc = rd_reg(fd, (uint8_t)r, &back);
		if (rc || back != want[r]) {
			printf("READBACK_MISMATCH reg 0x%02x want=%02x got=%02x rc=%d\n",
			       r, want[r], back, rc);
			return rc ? rc : -EIO;
		}
	}
	return 0;
}

static int verify_block(int fd, const uint8_t *want, int skip_apc)
{
	for (int r = 0; r < BLOCK; r++) {
		uint8_t cur = 0;
		int rc;

		if (skip_apc && (r == 0x08 || r == 0x09))
			continue;
		rc = rd_reg(fd, (uint8_t)r, &cur);
		if (rc) {
			printf("VERIFY_READ_ERR reg 0x%02x rc=%d\n", r, rc);
			return 0;
		}
		if (cur != want[r]) {
			printf("VERIFY_MISMATCH reg 0x%02x want=%02x got=%02x\n",
			       r, want[r], cur);
			return 0;
		}
	}
	return 1;
}

static int rollback(int fd, const uint8_t *orig)
{
	int ok = 1;

	/* Turn the APC/laser control pair back to its power-on value first. */
	for (int r = 0x08; r <= 0x09; r++) {
		int rc = wr_reg(fd, (uint8_t)r, orig[r]);
		printf("ROLLBACK reg 0x%02x <- 0x%02x rc=%d\n", r, orig[r], rc);
		if (rc)
			ok = 0;
		usleep(1000);
	}
	for (int r = 0; r < BLOCK; r++) {
		uint8_t back = 0;
		int rc;

		if (r == 0x08 || r == 0x09)
			continue;
		rc = wr_reg(fd, (uint8_t)r, orig[r]);
		if (rc) {
			printf("ROLLBACK reg 0x%02x <- 0x%02x rc=%d\n", r, orig[r], rc);
			ok = 0;
		}
		usleep(1000);
		rc = rd_reg(fd, (uint8_t)r, &back);
		if (rc || back != orig[r])
			ok = 0;
	}
	for (int r = 0x08; r <= 0x09; r++) {
		uint8_t back = 0;
		int rc = rd_reg(fd, (uint8_t)r, &back);
		if (rc || back != orig[r])
			ok = 0;
	}
	printf("ROLLBACK_VERIFY %s\n", ok ? "OK" : "FAILED");
	return ok;
}

int main(int argc, char **argv)
{
	const char *dev, *cal_path;
	uint8_t cal[CAL_SIZE], orig[BLOCK];
	int fd, rc, diffs = 0;
	uint32_t crc_stored, crc_calc;
	FILE *fp;
	struct ddm d;

	if (argc != 3) {
		fprintf(stderr, "usage: %s <i2cdev> <bob_ux3326_real.bin>\n", argv[0]);
		return 2;
	}
	dev = argv[1];
	cal_path = argv[2];
	fp = fopen(cal_path, "rb");
	if (!fp || fread(cal, 1, sizeof(cal), fp) != sizeof(cal)) {
		fprintf(stderr, "cannot read %s\n", cal_path);
		return 1;
	}
	fclose(fp);
	crc_stored = (uint32_t)cal[0x53c] | ((uint32_t)cal[0x53d] << 8) |
		     ((uint32_t)cal[0x53e] << 16) | ((uint32_t)cal[0x53f] << 24);
	crc_calc = crc32_le(cal, 0x53c);
	if (crc_stored != crc_calc) {
		fprintf(stderr, "cal CRC mismatch stored=%08x calc=%08x\n", crc_stored, crc_calc);
		return 1;
	}
	printf("=== UX3326 STAGED CALIBRATION WRITE (RAM-ONLY) ===\n");
	printf("cal crc32=0x%08x verified; target static block:\n", crc_stored);
	dump_block("target:", cal);
	fd = open(dev, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "open %s: %s\n", dev, strerror(errno));
		return 1;
	}
	for (int r = 0; r < BLOCK; r++) {
		rc = rd_reg(fd, (uint8_t)r, &orig[r]);
		if (rc) {
			fprintf(stderr, "baseline read reg 0x%02x rc=%d\n", r, rc);
			return 1;
		}
		if (orig[r] != cal[r])
			diffs++;
	}
	dump_block("baseline live:", orig);
	printf("baseline diff_count=%d\n", diffs);
	if (orig[0x08] != 0 || orig[0x09] != 0) {
		fprintf(stderr, "ABORT: baseline 0x08/0x09 is not power-on 0x00/0x00; no write\n");
		return 3;
	}
	d = read_ddm(fd, cal);
	print_ddm("BASELINE_DDM", &d);
	if (!ddm_sane(&d, 0)) {
		fprintf(stderr, "ABORT: baseline DDM outside safe pre-TX range; no write\n");
		return 3;
	}
	printf("--- STAGE A: non-APC static bytes (0x08/0x09 untouched) ---\n");
	rc = write_and_verify(fd, cal, orig, 1);
	if (rc || !verify_block(fd, cal, 1)) {
		printf("STAGE_A_FAILED rc=%d; rolling back\n", rc);
		rollback(fd, orig);
		close(fd);
		return 4;
	}
	for (int i = 0; i < 10; i++) {
		usleep(200000);
		d = read_ddm(fd, cal);
		print_ddm("STAGE_A_DDM", &d);
		if (!ddm_sane(&d, 0)) {
			printf("STAGE_A_ABORT unexpected DDM; rolling back\n");
			rollback(fd, orig);
			close(fd);
			return 5;
		}
	}
	printf("STAGE_A_OK non-APC static bytes match; no bias/power observed\n");
	printf("--- STAGE B: APC/laser control pair 0x08/0x09 only ---\n");
	rc = write_and_verify(fd, cal, orig, 0);
	if (rc || !verify_block(fd, cal, 0)) {
		printf("STAGE_B_FAILED rc=%d; rolling back\n", rc);
		rollback(fd, orig);
		close(fd);
		return 6;
	}
	for (int i = 0; i < 20; i++) {
		usleep(250000);
		d = read_ddm(fd, cal);
		print_ddm("STAGE_B_DDM", &d);
		if (!ddm_sane(&d, 0)) {
			printf("STAGE_B_UNEXPECTED_EMISSION_OR_FAULT; rolling back immediately\n");
			rollback(fd, orig);
			close(fd);
			return 7;
		}
	}
	if (!verify_block(fd, cal, 0)) {
		printf("FINAL_VERIFY_FAILED; rolling back\n");
		rollback(fd, orig);
		close(fd);
		return 8;
	}
	printf("FINAL_STATIC_INIT_OK full 0x00..0x27 readback matches; DDM stayed at zero bias / no optical output\n");
	close(fd);
	return 0;
}

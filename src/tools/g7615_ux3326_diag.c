// SPDX-License-Identifier: GPL-2.0
// RAM-only, strictly read-only UX3326 diagnostic for G7615 V1.
// Reads the documented register window (0x00..0x37), validates the factory
// 1344-byte calibration blob and decodes the DDM ADC values.
// No I2C writes are issued by this program.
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
#include <unistd.h>

#define UX3326_ADDR 0x60
#define UX3326_CAL_SIZE 1344
#define UX3326_LUT_LEN 84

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

static int i2c_read_reg(int fd, int addr, uint8_t reg, uint8_t *val)
{
	struct i2c_msg msgs[2];
	struct i2c_rdwr_ioctl_data x;
	int r;

	memset(msgs, 0, sizeof(msgs));
	msgs[0].addr = addr;
	msgs[0].flags = 0;
	msgs[0].len = 1;
	msgs[0].buf = &reg;
	msgs[1].addr = addr;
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

static int i2c_probe_addr(int fd, int addr)
{
	uint8_t b = 0;
	struct i2c_msg m = { .addr = addr, .flags = I2C_M_RD, .len = 1, .buf = &b };
	struct i2c_rdwr_ioctl_data x = { .msgs = &m, .nmsgs = 1 };
	int r = ioctl(fd, I2C_RDWR, &x);

	if (r < 0)
		return -errno;
	return r == 1 ? 0 : -EIO;
}

static double rd_le_double(const uint8_t *p)
{
	double v;

	memcpy(&v, p, sizeof(v));
	return v;
}

static unsigned int lut_entry(const uint8_t *cal, unsigned int off, unsigned int idx)
{
	return cal[off + 2U * idx] | ((unsigned int)cal[off + 2U * idx + 1U] << 8);
}

static int lut_index(double temp_c)
{
	int t = (int)temp_c;

	if (t < -38)
		return 0;
	if (t > 126)
		return UX3326_LUT_LEN - 1;
	return ((t + 38) >> 1) + 1;
}

struct lut_desc {
	const char *name;
	unsigned int off;
	unsigned int flag;
	unsigned int reg;
	unsigned int max_eighths;
};

static const struct lut_desc luts[] = {
	{ "bias",       0x038, 0x538, 0x04, 13 },
	{ "modulation", 0x0e0, 0x539, 0x06, 13 },
	{ "APD",        0x188, 0x53b, 0x1e, 10 },
	{ "APC",        0x230, 0x53a, 0x08, 10 },
};

static int lut_ok(const uint8_t *cal, const struct lut_desc *l)
{
	unsigned int fixed = ((unsigned int)cal[l->reg] << 2) | (cal[l->reg + 1U] & 3U);
	unsigned int prev = 0;

	if (!cal[l->flag])
		return 0;
	for (unsigned int i = 0; i < UX3326_LUT_LEN; i++) {
		unsigned int v = lut_entry(cal, l->off, i);
		unsigned int step = v > prev ? v - prev : prev - v;

		if (!v || v > 0x3ffU || v * 2U < fixed ||
		    v * 8U > fixed * l->max_eighths || (i && step * 8U > fixed))
			return 0;
		prev = v;
	}
	return 1;
}

int main(int argc, char **argv)
{
	const char *dev, *cal_path;
	int probe54 = 0;
	uint8_t cal[UX3326_CAL_SIZE];
	uint8_t regs[0x38];
	int fd, rc = 0;
	FILE *fp;
	uint32_t stored, calc;
	uint16_t raw_t, raw_v, raw_b, raw_p;
	double bias_slope, bias_off, temp_slope, temp_off;
	double volt_slope, volt_off, txp_slope, txp_off;
	double temp_c = 0.0, vcc_v = 0.0, bias_ma = 0.0, txp_dbm = -40.0;
	int temp_ok = 0, idx;

	if (argc < 3) {
		fprintf(stderr, "usage: %s <i2cdev> <bob_ux3326.bin> [--probe54]\n", argv[0]);
		return 2;
	}
	dev = argv[1];
	cal_path = argv[2];
	for (int i = 3; i < argc; i++)
		if (!strcmp(argv[i], "--probe54"))
			probe54 = 1;

	fp = fopen(cal_path, "rb");
	if (!fp) {
		fprintf(stderr, "open cal %s: %s\n", cal_path, strerror(errno));
		return 1;
	}
	if (fread(cal, 1, sizeof(cal), fp) != sizeof(cal)) {
		fprintf(stderr, "cal file short\n");
		fclose(fp);
		return 1;
	}
	fclose(fp);
	stored = (uint32_t)cal[0x53c] | ((uint32_t)cal[0x53d] << 8) |
		 ((uint32_t)cal[0x53e] << 16) | ((uint32_t)cal[0x53f] << 24);
	calc = crc32_le(cal, 0x53c);
	printf("=== UX3326 READ-ONLY DIAGNOSTIC ===\n");
	printf("cal_file=%s size=%u stored_crc32=0x%08x calc_crc32=0x%08x crc_ok=%d\n",
	       cal_path, UX3326_CAL_SIZE, stored, calc, stored == calc);
	printf("cal flags: bias=0x%02x mod=0x%02x apc=0x%02x apd=0x%02x\n",
	       cal[0x538], cal[0x539], cal[0x53a], cal[0x53b]);
	printf("cal static target 0x00..0x27:\n");
	for (int r = 0; r < 0x28; r += 8) {
		printf("  %02x:", r);
		for (int c = 0; c < 8; c++)
			printf(" %02x", cal[r + c]);
		printf("\n");
	}
	for (unsigned int i = 0; i < sizeof(luts) / sizeof(luts[0]); i++)
		printf("cal lut %-10s flag=%u usable=%d\n", luts[i].name,
		       cal[luts[i].flag], lut_ok(cal, &luts[i]));

	fd = open(dev, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "open %s: %s\n", dev, strerror(errno));
		return 1;
	}
	printf("device=%s addr=0x%02x (reads only)\n", dev, UX3326_ADDR);
	if (probe54) {
		int r54 = i2c_probe_addr(fd, 0x54);
		printf("probe 0x54 once: rc=%d (%s)\n", r54, r54 ? strerror(-r54) : "ACK");
	}
	for (int r = 0; r < 0x38; r++) {
		uint8_t v = 0xff;
		int rv = i2c_read_reg(fd, UX3326_ADDR, (uint8_t)r, &v);
		if (rv) {
			printf("reg 0x%02x: ERROR rc=%d (%s)\n", r, rv, strerror(-rv));
			regs[r] = 0xff;
			rc = 1;
		} else {
			regs[r] = v;
		}
	}
	printf("register dump 0x00..0x37:\n");
	for (int r = 0; r < 0x38; r += 16) {
		printf("  %02x:", r);
		for (int c = 0; c < 16 && r + c < 0x38; c++)
			printf(" %02x", regs[r + c]);
		printf("\n");
	}
	printf("static block diff (target cal -> live):\n");
	{
		int diffs = 0;
		for (int r = 0; r < 0x28; r++) {
			if (cal[r] != regs[r]) {
				printf("  reg 0x%02x: %02x -> %02x\n", r, cal[r], regs[r]);
				diffs++;
			}
		}
		printf("  diff_count=%d\n", diffs);
	}
	raw_t = ((uint16_t)regs[0x2e] << 8) | regs[0x2f];
	raw_v = ((uint16_t)regs[0x30] << 8) | regs[0x31];
	raw_b = ((uint16_t)regs[0x32] << 8) | regs[0x33];
	raw_p = ((uint16_t)regs[0x34] << 8) | regs[0x35];
	bias_slope = rd_le_double(&cal[0x4d8]);
	bias_off = rd_le_double(&cal[0x4e0]);
	temp_slope = rd_le_double(&cal[0x4e8]);
	temp_off = rd_le_double(&cal[0x4f0]);
	volt_slope = rd_le_double(&cal[0x4f8]);
	volt_off = rd_le_double(&cal[0x500]);
	txp_slope = rd_le_double(&cal[0x508]);
	txp_off = rd_le_double(&cal[0x510]);
	printf("coeffs: bias slope=%.9g off=%.9g | temp slope=%.9g off=%.9g\n",
	       bias_slope, bias_off, temp_slope, temp_off);
	printf("coeffs: volt slope=%.9g off=%.9g | txp slope=%.9g off=%.9g\n",
	       volt_slope, volt_off, txp_slope, txp_off);
	if (raw_t != 0 && raw_t != 0xffff) {
		temp_c = ((double)raw_t * temp_slope + temp_off) / 256.0;
		temp_ok = temp_c > -128.0 && temp_c < 128.0;
	}
	vcc_v = ((double)raw_v * volt_slope + volt_off) / 10000.0;
	if (vcc_v < 0.0)
		vcc_v = 0.0;
	bias_ma = ((double)raw_b * bias_slope + bias_off) / 500.0;
	if (bias_ma < 0.0)
		bias_ma = 0.0;
	{
		double p01uw = (double)raw_p * txp_slope + txp_off;
		if (p01uw <= 0.5)
			txp_dbm = -40.0;
		else
			txp_dbm = 10.0 * log10(p01uw * 1.0e-4);
	}
	printf("DDM raw: temp=0x%04x (%u) vcc=0x%04x (%u) bias=0x%04x (%u) txp=0x%04x (%u)\n",
	       raw_t, raw_t, raw_v, raw_v, raw_b, raw_b, raw_p, raw_p);
	printf("DDM decoded: temp=%s%.3f C vcc=%.4f V bias=%.3f mA txp=%.3f dBm\n",
	       temp_ok ? "" : "INVALID/", temp_c, vcc_v, bias_ma, txp_dbm);
	idx = temp_ok ? lut_index(temp_c) : -1;
	printf("LUT index=%d\n", idx);
	if (idx >= 0) {
		for (unsigned int i = 0; i < sizeof(luts) / sizeof(luts[0]); i++) {
			unsigned int v = lut_entry(cal, luts[i].off, (unsigned int)idx);
			unsigned int fixed = ((unsigned int)cal[luts[i].reg] << 2) |
					     (cal[luts[i].reg + 1U] & 3U);
			printf("  lut %-10s entry[%d]=%u fixed=%u would_write reg 0x%02x=0x%02x reg 0x%02x=0x%02x\n",
			       luts[i].name, idx, v, fixed, luts[i].reg, v >> 2,
			       luts[i].reg + 1U, v & 3U);
		}
	}
	close(fd);
	return rc;
}

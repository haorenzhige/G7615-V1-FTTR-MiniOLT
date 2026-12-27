// SPDX-License-Identifier: GPL-2.0
// RAM-only, single-bit reversible experiment on real PONMAC register raw 0x4412
// (FPP edtx_an_ctrl: bit12 an_en). It NEVER touches edtx_tx_cfg (0x4400), pondis/txen,
// laser controls or any other register. Only allowed if original value is the known
// reset state 0x000003e8; it sets bit12, observes read-only status registers for a short
// period, then writes the original value back and verifies readback. On any unexpected
// value it aborts without writing.
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>

static int fd; static uint32_t speed = 1000000;
static int xfer7(const uint8_t tx[7], uint8_t rx[7])
{
	struct spi_ioc_transfer tr; memset(&tr, 0, sizeof(tr));
	tr.tx_buf = (unsigned long)tx; tr.rx_buf = (unsigned long)rx; tr.len = 7; tr.speed_hz = speed; tr.bits_per_word = 8;
	errno = 0; return ioctl(fd, SPI_IOC_MESSAGE(1), &tr);
}
static int rd(uint32_t addr, uint32_t *val)
{
	uint8_t tx[7] = { (uint8_t)(addr >> 8), (uint8_t)(addr & 0xff), 0, 0, 0, 0, 0 }, rx[7];
	memset(rx, 0, sizeof(rx));
	if (xfer7(tx, rx) != 7) return -1;
	*val = ((uint32_t)rx[3] << 24) | ((uint32_t)rx[4] << 16) | ((uint32_t)rx[5] << 8) | rx[6];
	return 0;
}
static int wr(uint32_t addr, uint32_t val)
{
	uint8_t tx[7] = { (uint8_t)(0x80U | ((addr >> 8) & 0x7fU)), (uint8_t)(addr & 0xff),
	                  (uint8_t)(val >> 24), (uint8_t)(val >> 16), (uint8_t)(val >> 8), (uint8_t)val, 0x00 }, rx[7];
	memset(rx, 0, sizeof(rx));
	return xfer7(tx, rx) == 7 ? 0 : -1;
}
static void show(const char *tag, uint32_t addr)
{
	uint32_t v = 0; int r = rd(addr, &v);
	printf("  %-22s raw=0x%04x rc=%d value=0x%08x\n", tag, addr, r, v);
}
int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "/dev/spidev1.0";
	if (argc > 2) speed = (uint32_t)strtoul(argv[2], NULL, 0);
	const uint32_t REG = 0x4412, EXPECT_ORIG = 0x000003e8, BIT = 0x00001000;
	fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0) { perror("open"); return 1; }
	uint8_t mode = 0, bits = 8; uint32_t sp = speed;
	ioctl(fd, SPI_IOC_WR_MODE, &mode); ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits); ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &sp);
	uint32_t orig = 0, v = 0;
	printf("== PONMAC edtx_an_ctrl an_en single-bit reversible test ==\n");
	if (rd(REG, &orig) < 0) { fprintf(stderr, "read 0x4412 failed\n"); return 1; }
	printf("original 0x%04x = 0x%08x\n", REG, orig);
	if (orig != EXPECT_ORIG) { fprintf(stderr, "ABORT: original != expected 0x%08x, no write performed\n", EXPECT_ORIG); return 3; }
	printf("before:\n"); show("edtx_tx_cfg[0]", 0x4400); show("edtx_an_ctrl[0]", 0x4412); show("edtx_an_status[0]", 0x4413); show("edtx_an_local_base", 0x4414); show("edtx_an_lp_base", 0x4415); show("link_timer", 0x4416);
	uint32_t nv = orig | BIT;
	printf("WRITE raw=0x4412 value=0x%08x (set bit12 an_en; TX cfg untouched)\n", nv);
	if (wr(REG, nv) < 0) { fprintf(stderr, "write failed\n"); return 2; }
	int ok = 0; uint32_t rb = 0;
	for (int i = 0; i < 20; i++) {
		usleep(100000); /* 100 ms */
		if (rd(REG, &rb) < 0) continue;
		uint32_t st = 0; rd(0x4413, &st);
		printf("  t=%3dms reg0x4412=0x%08x status0x4413=0x%08x an_complete=%u link_status=%u\n", (i + 1) * 100, rb, st, (st >> 5) & 1, (st >> 2) & 1);
		if (rb == nv) ok = 1;
		if (i == 4 || i == 9 || i == 19) { uint32_t lb = 0, lp = 0, tx = 0; rd(0x4414, &lb); rd(0x4415, &lp); rd(0x4400, &tx); printf("    local_base=0x%08x lp_base=0x%08x tx_cfg=0x%08x\n", lb, lp, tx); }
	}
	if (!ok) fprintf(stderr, "WARNING: readback of 0x4412 never matched written value\n");
	printf("RESTORE raw=0x4412 value=0x%08x\n", orig);
	int rr = wr(REG, orig);
	usleep(100000);
	uint32_t fin = 0; rd(REG, &fin);
	printf("restore ioctl_rc=%d readback=0x%08x %s\n", rr, fin, fin == orig ? "RESTORED_OK" : "RESTORE_MISMATCH");
	printf("after restore:\n"); show("edtx_tx_cfg[0]", 0x4400); show("edtx_an_ctrl[0]", 0x4412); show("edtx_an_status[0]", 0x4413);
	close(fd);
	return (fin == orig && rr == 0) ? 0 : 4;
}

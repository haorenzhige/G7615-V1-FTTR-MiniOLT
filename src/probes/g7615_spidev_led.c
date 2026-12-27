// SPDX-License-Identifier: GPL-2.0
// Deliberately narrow first WRITE test for G7615 V1 RAM-only experiments.
// Only two registers are allowed: olt_led0 (raw 0x0007) and olt_led1 (raw 0x0008),
// both named by the vendor FPP database with a single bit field light_on (bit0).
// Everything else is refused. No laser/TX/SERDES/OLT-MAC registers are writable here.
//
// Vendor frame (peripheral.ko cmd 0x36 -> bspdriver spi_writebs):
//   7 bytes: { 0x80 | ((addr>>8)&0x7f), addr&0xff, val_be[31:24], [23:16], [15:8], [7:0], 0x00 }
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>

int main(int argc, char **argv)
{
	if (argc != 5 || strcmp(argv[1], "--set-led") != 0) {
		fprintf(stderr, "usage: %s --set-led <0|1> <0|1> /dev/spidev1.0\n", argv[0]);
		return 2;
	}
	int which = atoi(argv[2]);
	int bit = atoi(argv[3]);
	if ((which != 0 && which != 1) || (bit != 0 && bit != 1)) { fprintf(stderr, "only led index 0/1 and bit 0/1\n"); return 2; }
	uint32_t addr = which == 0 ? 0x0007U : 0x0008U; /* olt_led0 / olt_led1 only */
	const char *path = argv[4];
	int fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0) { fprintf(stderr, "open %s: %s\n", path, strerror(errno)); return 1; }
	uint8_t mode = 0, bits = 8; uint32_t speed = 1000000;
	ioctl(fd, SPI_IOC_WR_MODE, &mode); ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits); ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed);
	uint32_t val = bit ? 1U : 0U;
	uint8_t tx[7] = { (uint8_t)(0x80U | ((addr >> 8) & 0x7fU)), (uint8_t)(addr & 0xffU),
	                  (uint8_t)(val >> 24), (uint8_t)(val >> 16), (uint8_t)(val >> 8), (uint8_t)val, 0x00 };
	uint8_t rx[7]; memset(rx, 0, sizeof(rx));
	struct spi_ioc_transfer tr; memset(&tr, 0, sizeof(tr));
	tr.tx_buf = (unsigned long)tx; tr.rx_buf = (unsigned long)rx; tr.len = 7; tr.speed_hz = speed; tr.bits_per_word = 8;
	errno = 0;
	int r = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);
	printf("WRITE-LED index=%d raw=0x%04x value=0x%08x frame=", which, addr, val);
	for (int i = 0; i < 7; i++) printf("%02x%s", tx[i], i == 6 ? "" : " ");
	printf(" ioctl=%d errno=%d (%s)\n", r, errno, strerror(errno));
	close(fd);
	return r == 7 ? 0 : 1;
}

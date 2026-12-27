// SPDX-License-Identifier: GPL-2.0
// Read-only probe of the vendor mini-OLT SPI register frame on a Linux spidev node.
// Vendor peripheral.ko 0x35 -> bspdriver spi_readbs(bus, buf[3], &val):
//   tx: addr_hi7, addr_lo8, 0x00 ; then rx 4 bytes (MSB first) => u32.
// Here implemented as one full-duplex 7-byte transfer (MOSI zero during rx phase).
// Only sends read frames (addr bit15 = 0). No write frame is implemented.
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
	const char *path = argc > 1 ? argv[1] : "/dev/spidev1.0";
	int fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0) { fprintf(stderr, "open %s: %s\n", path, strerror(errno)); return 1; }
	uint8_t mode = 0, bits = 8;
	uint32_t speed = 1000000;
	if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0) perror("SPI_IOC_WR_MODE");
	if (ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0) perror("SPI_IOC_WR_BITS_PER_WORD");
	if (ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) perror("SPI_IOC_WR_MAX_SPEED_HZ");
	uint32_t rmode = 0, rspeed = 0; uint8_t rbits = 0;
	ioctl(fd, SPI_IOC_RD_MODE, &rmode); ioctl(fd, SPI_IOC_RD_MAX_SPEED_HZ, &rspeed); ioctl(fd, SPI_IOC_RD_BITS_PER_WORD, &rbits);
	printf("%s: mode=%u bits=%u speed=%u\n", path, rmode, rbits, rspeed);

	if (argc >= 5 && !strcmp(argv[2], "range")) {
		uint32_t first = (uint32_t)strtoul(argv[3], NULL, 0);
		uint32_t last = (uint32_t)strtoul(argv[4], NULL, 0);
		int show_all = argc > 5 && !strcmp(argv[5], "all");
		unsigned int nonzero = 0, ones = 0, zero = 0, err = 0;
		for (uint32_t addr = first; addr <= last && addr <= 0x7fff; addr++) {
			uint8_t tx[7] = { (uint8_t)(addr >> 8), (uint8_t)(addr & 0xff), 0, 0, 0, 0, 0 };
			uint8_t rx[7]; memset(rx, 0, sizeof(rx));
			struct spi_ioc_transfer tr; memset(&tr, 0, sizeof(tr));
			tr.tx_buf = (unsigned long)tx; tr.rx_buf = (unsigned long)rx;
			tr.len = 7; tr.speed_hz = speed; tr.bits_per_word = 8;
			int r = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);
			if (r != 7) { printf("0x%04x ERR ioctl=%d errno=%d\n", addr, r, errno); err++; continue; }
			uint32_t val = ((uint32_t)rx[3] << 24) | ((uint32_t)rx[4] << 16) | ((uint32_t)rx[5] << 8) | rx[6];
			if (val == 0xffffffffU) ones++; else if (val == 0U) zero++; else nonzero++;
			if (show_all || (val != 0U && val != 0xffffffffU)) {
				printf("0x%04x = 0x%08x  (rx %02x %02x %02x | %02x %02x %02x %02x)\n", addr, val,
				       rx[0], rx[1], rx[2], rx[3], rx[4], rx[5], rx[6]);
			}
		}
		printf("summary %04x..%04x: nonzero=%u zero=%u all-ones=%u errors=%u\n", first, last, nonzero, zero, ones, err);
		close(fd);
		return err ? 1 : 0;
	}

	for (int a = 2; a < argc; a++) {
		uint32_t addr = (uint32_t)strtoul(argv[a], NULL, 0) & 0x7fff;
		uint8_t tx[7] = { (uint8_t)(addr >> 8), (uint8_t)(addr & 0xff), 0, 0, 0, 0, 0 };
		uint8_t rx[7]; memset(rx, 0, sizeof(rx));
		struct spi_ioc_transfer tr; memset(&tr, 0, sizeof(tr));
		tr.tx_buf = (unsigned long)tx; tr.rx_buf = (unsigned long)rx;
		tr.len = 7; tr.speed_hz = speed; tr.bits_per_word = 8; tr.cs_change = 0;
		int r = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);
		uint32_t val = ((uint32_t)rx[3] << 24) | ((uint32_t)rx[4] << 16) | ((uint32_t)rx[5] << 8) | rx[6];
		printf("read addr=0x%04x ioctl=%d errno=%d (%s) rx=", addr, r, errno, strerror(errno));
		for (int i = 0; i < 7; i++) printf("%02x ", rx[i]);
		printf(" -> value=0x%08x\n", val);
	}
	close(fd);
	return 0;
}

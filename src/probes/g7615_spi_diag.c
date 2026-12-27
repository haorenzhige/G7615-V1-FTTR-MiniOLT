// SPDX-License-Identifier: GPL-2.0
// Read-only SPI timing/consistency diagnostic for the G7615 V1 mini-OLT register frame.
// usage: g7615_spi_diag <dev> <speed_hz> <delay_us_before_each> <dummy_hex 00|ff> <addr...>
// Always sends a 7-byte full-duplex frame: tx={hi7,lo,0x00,dummy,dummy,dummy,dummy}.
// It never sets the write bit (bit15=0 for addr<=0x7fff).
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>

int main(int argc, char **argv)
{
	if (argc < 6) { fprintf(stderr, "usage: %s <dev> <speed_hz> <delay_us> <dummy_00|ff> <addr...>\n", argv[0]); return 2; }
	const char *path = argv[1];
	uint32_t speed = (uint32_t)strtoul(argv[2], NULL, 0);
	unsigned delay_us = (unsigned)strtoul(argv[3], NULL, 0);
	uint32_t dummy = (uint32_t)strtoul(argv[4], NULL, 16); dummy &= 0xff;
	int fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0) { fprintf(stderr, "open %s: %s\n", path, strerror(errno)); return 1; }
	uint8_t mode = 0, bits = 8;
	if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0) perror("WR_MODE");
	if (ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0) perror("WR_BITS");
	if (ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) perror("WR_SPEED");
	uint32_t rspeed = 0; ioctl(fd, SPI_IOC_RD_MAX_SPEED_HZ, &rspeed);
	printf("%s: mode=0 bits=8 speed=%u delay_us=%u dummy=0x%02x\n", path, rspeed, delay_us, dummy);
	struct timespec t0; clock_gettime(CLOCK_MONOTONIC, &t0);
	for (int a = 5; a < argc; a++) {
		uint32_t addr = (uint32_t)strtoul(argv[a], NULL, 0) & 0x7fff;
		if (delay_us) usleep(delay_us);
		uint8_t tx[7] = { (uint8_t)(addr >> 8), (uint8_t)(addr & 0xff), 0x00, (uint8_t)dummy, (uint8_t)dummy, (uint8_t)dummy, (uint8_t)dummy };
		uint8_t rx[7]; memset(rx, 0, sizeof(rx));
		struct spi_ioc_transfer tr; memset(&tr, 0, sizeof(tr));
		tr.tx_buf = (unsigned long)tx; tr.rx_buf = (unsigned long)rx; tr.len = 7; tr.speed_hz = speed; tr.bits_per_word = 8;
		struct timespec ta; clock_gettime(CLOCK_MONOTONIC, &ta);
		errno = 0;
		int r = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);
		int e = errno;
		uint32_t val = ((uint32_t)rx[3] << 24) | ((uint32_t)rx[4] << 16) | ((uint32_t)rx[5] << 8) | rx[6];
		printf("t=%ld.%06ld addr=0x%04x ioctl=%d errno=%d rx=", (long)(ta.tv_sec - t0.tv_sec), ta.tv_nsec / 1000, addr, r, e);
		for (int i = 0; i < 7; i++) printf("%02x%s", rx[i], i == 6 ? "" : " ");
		printf(" val=0x%08x\n", val);
	}
	close(fd);
	return 0;
}

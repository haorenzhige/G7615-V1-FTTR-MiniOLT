// SPDX-License-Identifier: GPL-2.0
// Read-only ghost/mirror validator for G7615 V1 mini-OLT SPI register reads.
// For every candidate address C, read three known PONMAC registers (seeds) and C after each:
//   seed 0x4400 -> observed 0x00000005
//   seed 0x4413 -> observed 0x01a00080
//   seed 0x4410 -> observed 0xb6ab31e0
// If C returns exactly the corresponding seed value in all three trials, C is classified as
// a ghost/mirror read (unimplemented address returning the previous PONMAC read value).
// Otherwise it is a real read; values are checked for consistency across trials.
// NO write frames are ever generated.
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>

static int fd; static uint32_t speed;
static int rd(uint32_t addr, uint32_t *val)
{
	uint8_t tx[7] = { (uint8_t)(addr >> 8), (uint8_t)(addr & 0xff), 0, 0, 0, 0, 0 };
	uint8_t rx[7]; memset(rx, 0, sizeof(rx));
	struct spi_ioc_transfer tr; memset(&tr, 0, sizeof(tr));
	tr.tx_buf = (unsigned long)tx; tr.rx_buf = (unsigned long)rx; tr.len = 7; tr.speed_hz = speed; tr.bits_per_word = 8;
	int r = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);
	if (r != 7) return -1;
	*val = ((uint32_t)rx[3] << 24) | ((uint32_t)rx[4] << 16) | ((uint32_t)rx[5] << 8) | rx[6];
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 5) { fprintf(stderr, "usage: %s <dev> <speed_hz> <first> <last> [all]\n", argv[0]); return 2; }
	const char *path = argv[1]; speed = (uint32_t)strtoul(argv[2], NULL, 0);
	uint32_t first = (uint32_t)strtoul(argv[3], NULL, 0), last = (uint32_t)strtoul(argv[4], NULL, 0);
	int show_all = argc > 5 && !strcmp(argv[5], "all");
	if (last > 0x7fff) last = 0x7fff;
	fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0) { perror("open"); return 1; }
	uint8_t mode = 0, bits = 8;
	ioctl(fd, SPI_IOC_WR_MODE, &mode); ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits); ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed);
	const uint32_t seeds[3] = { 0x4400, 0x4413, 0x4410 };
	uint32_t seedv[3]; int have = 0;
	for (int i = 0; i < 3; i++) { uint32_t v = 0; if (rd(seeds[i], &v) == 0) { seedv[i] = v; have++; } }
	printf("validate %s speed=%u range=0x%04x..0x%04x seeds: 0x4400->0x%08x 0x4413->0x%08x 0x4410->0x%08x\n", path, speed, first, last, seedv[0], seedv[1], seedv[2]);
	unsigned valid = 0, valid_nonzero = 0, valid_zero = 0, ghost = 0, unstable = 0, errors = 0;
	for (uint32_t a = first; a <= last; a++) {
		if (a == seeds[0] || a == seeds[1] || a == seeds[2]) continue;
		uint32_t vals[3]; int is_ghost = 1, err = 0;
		for (int i = 0; i < 3; i++) {
			uint32_t s = 0, v = 0;
			if (rd(seeds[i], &s) < 0 || rd(a, &v) < 0) { err = 1; break; }
			vals[i] = v;
			if (v != seedv[i]) is_ghost = 0;
		}
		if (err) { errors++; continue; }
		if (is_ghost) { ghost++; continue; }
		valid++;
		int consistent = (vals[0] == vals[1] && vals[1] == vals[2]);
		if (!consistent) unstable++;
		if (vals[0] != 0) valid_nonzero++; else valid_zero++;
		if (show_all || vals[0] != 0)
			printf("%s0x%04x = 0x%08x  trials=[0x%08x,0x%08x,0x%08x]\n", consistent ? "" : "UNSTABLE ", a, vals[0], vals[0], vals[1], vals[2]);
	}
	printf("summary range=0x%04x..0x%04x valid=%u valid_nonzero=%u valid_zero=%u ghost_mirror=%u unstable=%u errors=%u\n", first, last, valid, valid_nonzero, valid_zero, ghost, unstable, errors);
	close(fd);
	return errors ? 1 : 0;
}

// SPDX-License-Identifier: GPL-2.0
// Narrow emergency TX-off tool for G7615 V1 RAM-only experiments.
// Reads raw0x4400, prints it, writes the known reset-safe value 0x00000005
// (pondis_soft=1, txen=0, scren=1) and verifies readback. No other register
// is written. Usage: g7615_fpga_txoff [--status-only] [/dev/spidev1.0]
#include <errno.h>
#include <fcntl.h>
#include <linux/spi/spidev.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int xfer7(int fd, uint8_t tx[7], uint8_t rx[7])
{
	struct spi_ioc_transfer tr;

	memset(&tr, 0, sizeof(tr));
	tr.tx_buf = (unsigned long)tx;
	tr.rx_buf = (unsigned long)rx;
	tr.len = 7;
	tr.speed_hz = 1000000;
	tr.bits_per_word = 8;
	return ioctl(fd, SPI_IOC_MESSAGE(1), &tr);
}

static int read_raw(int fd, uint32_t addr, uint32_t *val)
{
	uint8_t tx[7] = { (uint8_t)((addr >> 8) & 0x7f), (uint8_t)addr, 0, 0, 0, 0, 0 };
	uint8_t rx[7] = { 0 };
	int r = xfer7(fd, tx, rx);

	if (r != 7)
		return r < 0 ? -errno : -EIO;
	*val = ((uint32_t)rx[3] << 24) | ((uint32_t)rx[4] << 16) |
	       ((uint32_t)rx[5] << 8) | rx[6];
	return 0;
}

static int write_raw(int fd, uint32_t addr, uint32_t val)
{
	uint8_t tx[7] = { (uint8_t)(0x80 | ((addr >> 8) & 0x7f)), (uint8_t)addr,
			  (uint8_t)(val >> 24), (uint8_t)(val >> 16),
			  (uint8_t)(val >> 8), (uint8_t)val, 0 };
	uint8_t rx[7] = { 0 };
	int r = xfer7(fd, tx, rx);

	return r == 7 ? 0 : (r < 0 ? -errno : -EIO);
}

int main(int argc, char **argv)
{
	int status_only = 0, rc = 0;
	const char *dev = "/dev/spidev1.0";
	int fd;
	uint32_t v0, v1;
	uint8_t mode = 0, bits = 8;
	uint32_t speed = 1000000;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--status-only"))
			status_only = 1;
		else
			dev = argv[i];
	}
	fd = open(dev, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		perror("open spidev");
		return 1;
	}
	ioctl(fd, SPI_IOC_WR_MODE, &mode);
	ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits);
	ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed);
	if (read_raw(fd, 0x4400, &v0)) {
		fprintf(stderr, "read raw0x4400 failed\n");
		close(fd);
		return 1;
	}
	printf("TX_CFG_RAW_0x4400_BEFORE=0x%08x txen=%u pondis_soft=%u\n",
	       v0, (v0 >> 1) & 1U, v0 & 1U);
	if (!status_only) {
		int w = write_raw(fd, 0x4400, 0x00000005U);
		usleep(50000);
		printf("WRITE raw0x4400=0x00000005 rc=%d\n", w);
		if (w || read_raw(fd, 0x4400, &v1) || v1 != 0x00000005U) {
			printf("TXOFF_VERIFY_FAILED readback=0x%08x\n", v1);
			rc = 1;
		} else {
			printf("TXOFF_VERIFY_OK readback=0x%08x txen=%u pondis_soft=%u\n",
			       v1, (v1 >> 1) & 1U, v1 & 1U);
		}
	}
	close(fd);
	return rc;
}

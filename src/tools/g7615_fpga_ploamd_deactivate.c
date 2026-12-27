// SPDX-License-Identifier: GPL-2.0
// Send one GPON Deactivate_ONU-ID (PLOAMd msg_id 0x05) to ONU-ID 1 through
// the vendor-proven dplm_data0..2 / dplm_ctl registers (raw 0x44a1..0x44a3,
// 0x44a0). Saves and restores those four registers; no TX/laser enable write.
#include <errno.h>
#include <fcntl.h>
#include <linux/spi/spidev.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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

static int rd(int fd, uint32_t addr, uint32_t *v)
{
	uint8_t tx[7] = { (addr >> 8) & 0x7f, addr & 0xff, 0 };
	uint8_t rx[7] = { 0 };
	int r = xfer7(fd, tx, rx);

	if (r != 7)
		return r < 0 ? -errno : -EIO;
	*v = ((uint32_t)rx[3] << 24) | ((uint32_t)rx[4] << 16) |
	     ((uint32_t)rx[5] << 8) | rx[6];
	return 0;
}

static int wr(int fd, uint32_t addr, uint32_t v)
{
	uint8_t tx[7] = { 0x80 | ((addr >> 8) & 0x7f), addr & 0xff,
			  v >> 24, v >> 16, v >> 8, v, 0 };
	uint8_t rx[7] = { 0 };
	int r = xfer7(fd, tx, rx);

	return r == 7 ? 0 : (r < 0 ? -errno : -EIO);
}

int main(int argc, char **argv)
{
	const char *dev = argc > 1 ? argv[1] : "/dev/spidev1.0";
	uint32_t onu_id = argc > 2 ? strtoul(argv[2], NULL, 0) : 1;
	uint32_t orig[4], v = 0;
	int fd, rc = 0;
	uint8_t mode = 0, bits = 8;
	uint32_t speed = 1000000;

	fd = open(dev, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		perror("open spidev");
		return 1;
	}
	ioctl(fd, SPI_IOC_WR_MODE, &mode);
	ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits);
	ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed);
	for (int i = 0; i < 4; i++) {
		if (rd(fd, 0x44a0 + i, &orig[i])) {
			fprintf(stderr, "read orig[%d] failed\n", i);
			return 1;
		}
	}
	printf("ORIG ctl=%08x data0=%08x data1=%08x data2=%08x\n",
	       orig[0], orig[1], orig[2], orig[3]);
	printf("SEND Deactivate_ONU-ID onu_id=0x%02x msg_id=0x05\n", onu_id);
	rc |= wr(fd, 0x44a1, (onu_id & 0xff) << 24 | 0x00050000U);
	rc |= wr(fd, 0x44a2, 0);
	rc |= wr(fd, 0x44a3, 0);
	rc |= wr(fd, 0x44a0, 0x7);
	for (int i = 0; i < 20; i++) {
		usleep(5000);
		if (rd(fd, 0x44a0, &v)) {
			rc = 1;
			break;
		}
		if (!(v & 1)) {
			printf("PLOAMD_DONE ctl=%08x after %d ms\n", v, (i + 1) * 5);
			break;
		}
	}
	printf("PLOAMD_CTL_FINAL=%08x\n", v);
	/* Put the four PLOAMd window registers back exactly as found. */
	for (int i = 0; i < 4; i++)
		rc |= wr(fd, 0x44a0 + i, orig[i]);
	for (int i = 0; i < 4; i++) {
		uint32_t back = 0;
		rd(fd, 0x44a0 + i, &back);
		printf("RESTORE reg=%04x back=%08x %s\n", 0x44a0 + i, back,
		       back == orig[i] ? "OK" : "MISMATCH");
		if (back != orig[i])
			rc = 1;
	}
	close(fd);
	return rc ? 1 : 0;
}

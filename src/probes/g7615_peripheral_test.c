// SPDX-License-Identifier: GPL-2.0
// Test /dev/peripheral ioctl 0x35/0x36 against the SPI register path.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

int main(void)
{
	uint8_t req[16] = { 0 };
	uint32_t addr = 0x0000, val;
	int fd = open("/dev/peripheral", O_RDWR);

	if (fd < 0) {
		perror("open /dev/peripheral");
		return 1;
	}
	req[2] = (addr >> 8) & 0x7f;
	req[3] = addr & 0xff;
	if (ioctl(fd, 0x35, req) < 0) {
		perror("ioctl read 0x35");
		return 1;
	}
	memcpy(&val, req + 12, 4);
	printf("ioctl 0x35 read raw0x%04x = 0x%08x status=%u,%u\n", addr, val, req[0], req[1]);
	req[2] = 0x80 | ((addr >> 8) & 0x7f);
	req[3] = addr & 0xff;
	req[4] = 0;
	req[5] = 0x20;
	req[6] = 0x23;
	req[7] = 0x07;
	if (ioctl(fd, 0x36, req) < 0) {
		perror("ioctl write 0x36");
		return 1;
	}
	printf("ioctl 0x36 write status=%u,%u\n", req[0], req[1]);
	close(fd);
	return 0;
}

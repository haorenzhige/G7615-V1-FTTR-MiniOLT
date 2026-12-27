// SPDX-License-Identifier: GPL-2.0
// Read-only I2C probe tool for G7615 V1 RAM-only experiments.
// Uses Linux i2c-dev I2C_RDWR. Never writes to the bus.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>

static int read_regs(int fd, int addr, int reg, int len, unsigned char *out)
{
	struct i2c_msg msgs[2];
	unsigned char rb = (unsigned char)reg;
	memset(msgs, 0, sizeof(msgs));
	msgs[0].addr = addr; msgs[0].flags = 0; msgs[0].len = 1; msgs[0].buf = &rb;
	msgs[1].addr = addr; msgs[1].flags = I2C_M_RD; msgs[1].len = len; msgs[1].buf = out;
	struct i2c_rdwr_ioctl_data x = { .msgs = msgs, .nmsgs = 2 };
	int r = ioctl(fd, I2C_RDWR, &x);
	if (r < 0) return -errno;
	return r == 2 ? 0 : -EIO;
}

static int probe_addr(int fd, int addr)
{
	unsigned char b = 0;
	struct i2c_msg m = { .addr = addr, .flags = I2C_M_RD, .len = 1, .buf = &b };
	struct i2c_rdwr_ioctl_data x = { .msgs = &m, .nmsgs = 1 };
	int r = ioctl(fd, I2C_RDWR, &x);
	if (r < 0) return -errno;
	return r == 1 ? 0 : -EIO;
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: %s <busnum> scan [first last] | read <addr> <reg> [len] | dump <addr> [first last]\n", argv[0]);
		return 2;
	}
	char path[64];
	snprintf(path, sizeof(path), "/dev/i2c-%s", argv[1]);
	int fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0) { fprintf(stderr, "open %s: %s\n", path, strerror(errno)); return 1; }
	int rc = 0;
	if (!strcmp(argv[2], "scan")) {
		int first = argc > 3 ? (int)strtol(argv[3], NULL, 0) : 0x08;
		int last = argc > 4 ? (int)strtol(argv[4], NULL, 0) : 0x77;
		printf("scan %s 0x%02x..0x%02x\n", path, first, last);
		for (int a = first; a <= last; a++) {
			int r = probe_addr(fd, a);
			if (r == 0) printf("  ACK 0x%02x\n", a);
			else if (r != -EREMOTEIO && r != -ENXIO && r != -EIO) printf("  0x%02x err=%d (%s)\n", a, r, strerror(-r));
		}
	} else if (!strcmp(argv[2], "read") && argc >= 5) {
		int addr = (int)strtol(argv[3], NULL, 0), reg = (int)strtol(argv[4], NULL, 0);
		int len = argc > 6 ? (int)strtol(argv[6], NULL, 0) : 1;
		if (len < 1 || len > 64) len = 1;
		unsigned char buf[64];
		memset(buf, 0, sizeof(buf));
		int r = read_regs(fd, addr, reg, len, buf);
		printf("read %s addr=0x%02x reg=0x%02x len=%d rc=%d (%s)\n", path, addr, reg, len, r, r ? strerror(-r) : "ok");
		if (!r) { for (int i = 0; i < len; i++) printf("%02x%s", buf[i], (i + 1) % 16 ? " " : "\n"); printf("\n"); }
		rc = r ? 1 : 0;
	} else if (!strcmp(argv[2], "dump") && argc >= 4) {
		int addr = (int)strtol(argv[3], NULL, 0);
		int first = argc > 4 ? (int)strtol(argv[4], NULL, 0) : 0x00;
		int last = argc > 5 ? (int)strtol(argv[5], NULL, 0) : 0x37;
		/* Read one register at a time so a single NACK does not abort the dump. */
		for (int bed = first; bed <= last; bed++) {
			unsigned char v = 0xff;
			int r = read_regs(fd, addr, bed, 1, &v);
			if (r) printf("  reg 0x%02x: ERR %d (%s)\n", bed, r, strerror(-r));
			else printf("  reg 0x%02x: 0x%02x\n", bed, v);
			if (r) rc = 1;
			usleep(1000);
		}
	} else { fprintf(stderr, "bad args\n"); rc = 2; }
	close(fd);
	return rc;
}

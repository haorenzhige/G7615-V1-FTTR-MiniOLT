// SPDX-License-Identifier: GPL-2.0
// Read-only helper: read bytes from another process's /proc/<pid>/mem.
// usage: g7615_read_proc_mem <pid> <addr> <len>
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	char path[64], buf[4096];
	unsigned long addr;
	size_t len, i;
	ssize_t n;
	int fd, pid;

	if (argc != 4) {
		fprintf(stderr, "usage: %s <pid> <addr> <len>\n", argv[0]);
		return 2;
	}
	pid = atoi(argv[1]);
	addr = strtoul(argv[2], NULL, 0);
	len = strtoul(argv[3], NULL, 0);
	if (len > sizeof(buf))
		len = sizeof(buf);
	snprintf(path, sizeof(path), "/proc/%d/mem", pid);
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		perror("open");
		return 1;
	}
	n = pread(fd, buf, len, (off_t)addr);
	if (n < 0) {
		perror("pread");
		return 1;
	}
	printf("addr=0x%lx len=%zd\n", addr, n);
	for (i = 0; i < (size_t)n; i++)
		printf("%02x ", (unsigned char)buf[i]);
	printf("\n");
	for (i = 0; i < (size_t)n; i++)
		putchar((buf[i] >= 0x20 && buf[i] < 0x7f) ? buf[i] : '.');
	printf("\n");
	close(fd);
	return 0;
}

// SPDX-License-Identifier: GPL-2.0
// Renew the kernel peripheral_compat TX safety lease while an experiment
// needs TX enabled. Stops renewing when this process exits or is killed.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	int seconds = argc > 1 ? atoi(argv[1]) : 0;
	int fd = open("/dev/peripheral", O_RDWR);
	int i = 0;

	if (fd < 0) {
		perror("open /dev/peripheral");
		return 1;
	}
	for (;;) {
		if (ioctl(fd, 0x39, 0) < 0) {
			perror("ioctl heartbeat");
			close(fd);
			return 1;
		}
		if (!(i++ % 5))
			printf("TX_LEASE_HEARTBEAT ok i=%d\n", i);
		fflush(stdout);
		if (seconds > 0 && i >= seconds * 5)
			break;
		usleep(200000);
	}
	close(fd);
	return 0;
}

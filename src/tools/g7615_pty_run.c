// SPDX-License-Identifier: GPL-2.0
// Run a child under a pseudo-terminal and copy its output to a size-capped log.
// Needed because the vendor ARM32 xpondrv becomes block-buffered when stdout
// is a pipe/file; a PTY keeps its log lines flushing promptly.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#define LOG_CAP (256U * 1024U)

int main(int argc, char **argv)
{
	int master, slave, logfd, status = 0;
	char *slave_name, buf[4096];
	pid_t pid;
	size_t log_bytes = 0;

	if (argc < 3) {
		fprintf(stderr, "usage: %s <logfile> <program> [args...]\n", argv[0]);
		return 2;
	}
	master = posix_openpt(O_RDWR | O_NOCTTY);
	if (master < 0 || grantpt(master) || unlockpt(master)) {
		perror("posix_openpt");
		return 1;
	}
	slave_name = ptsname(master);
	if (!slave_name) {
		perror("ptsname");
		return 1;
	}
	logfd = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (logfd < 0) {
		perror("open log");
		return 1;
	}
	pid = fork();
	if (pid < 0) {
		perror("fork");
		return 1;
	}
	if (pid == 0) {
		setsid();
		slave = open(slave_name, O_RDWR);
		if (slave < 0)
			_exit(127);
		ioctl(slave, TIOCSCTTY, 0);
		dup2(slave, 0);
		dup2(slave, 1);
		dup2(slave, 2);
		if (slave > 2)
			close(slave);
		close(master);
		close(logfd);
		execvp(argv[2], &argv[2]);
		perror("execvp");
		_exit(127);
	}
	close(logfd);
	{
		int lf = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC, 0644);

		if (lf < 0)
			return 1;
		for (;;) {
			ssize_t n = read(master, buf, sizeof(buf));

			if (n <= 0)
				break;
			if (write(lf, buf, n) < 0) {
				/* keep draining the PTY even if the log disk fails */
			}
			log_bytes += (size_t)n;
			if (log_bytes >= LOG_CAP) {
				(void)ftruncate(lf, 0);
				(void)lseek(lf, 0, SEEK_SET);
				log_bytes = 0;
			}
		}
		close(lf);
	}
	waitpid(pid, &status, 0);
	return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

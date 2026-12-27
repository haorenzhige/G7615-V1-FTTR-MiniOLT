// SPDX-License-Identifier: GPL-2.0
// Tiny static TCP shell server for RAM-only vendor-kernel diagnostics.
// Listens on 0.0.0.0:4444 and runs /bin/sh -i per connection.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	int port = argc > 1 ? atoi(argv[1]) : 4444;
	int srv, one = 1;
	struct sockaddr_in sa;

	signal(SIGCHLD, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	srv = socket(AF_INET, SOCK_STREAM, 0);
	if (srv < 0) {
		perror("socket");
		return 1;
	}
	setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_ANY);
	sa.sin_port = htons((unsigned short)port);
	if (bind(srv, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		perror("bind");
		return 1;
	}
	if (listen(srv, 8) < 0) {
		perror("listen");
		return 1;
	}
	fprintf(stderr, "g7615_ram_agent listening on 0.0.0.0:%d\n", port);
	for (;;) {
		int c = accept(srv, NULL, NULL);
		pid_t pid;

		if (c < 0) {
			if (errno == EINTR)
				continue;
			perror("accept");
			sleep(1);
			continue;
		}
		pid = fork();
		if (pid == 0) {
			close(srv);
			setsid();
			dup2(c, 0);
			dup2(c, 1);
			dup2(c, 2);
			if (c > 2)
				close(c);
			execl("/bin/sh", "sh", "-i", (char *)NULL);
			perror("execl");
			_exit(127);
		}
		close(c);
	}
}

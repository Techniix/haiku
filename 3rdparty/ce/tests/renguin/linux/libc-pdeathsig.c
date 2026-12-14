/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * prctl(PR_SET_PDEATHSIG) under Renguin (static glibc program; batch 20,
 * found through LTP prctl01 and prctl02). Before, the option was accepted
 * and ignored, PR_GET_PDEATHSIG was EINVAL and no signal ever came. One
 * line per part that worked, then "ok".
 *
 *  get      PR_GET_PDEATHSIG reads back what PR_SET_PDEATHSIG set; 0
 *           clears it; a signal above 64 is EINVAL
 *  fork     a forked child starts with none (Linux clears it at fork)
 *  exec     it stays across exec (this program runs itself again)
 *  death    a child that set SIGUSR1 gets it when its parent ends
 *  native   (no line) the signal comes from a Linux parent only: Renguin
 *           sends it in the parent's exit, which a native parent never
 *           runs through
 */

#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>


#define CHECK(condition, ...) \
	do { \
		if (!(condition)) { \
			printf("FAIL %s:%d: ", __func__, __LINE__); \
			printf(__VA_ARGS__); \
			printf(" (errno %d %s)\n", errno, strerror(errno)); \
			exit(1); \
		} \
	} while (0)


static int
get_pdeathsig(void)
{
	int signal = -1;
	CHECK(prctl(PR_GET_PDEATHSIG, &signal) == 0, "PR_GET_PDEATHSIG");
	return signal;
}


static void
test_get(void)
{
	CHECK(get_pdeathsig() == 0, "initial value %d", get_pdeathsig());
	CHECK(prctl(PR_SET_PDEATHSIG, SIGUSR2) == 0, "PR_SET_PDEATHSIG");
	CHECK(get_pdeathsig() == SIGUSR2, "read back %d", get_pdeathsig());
	errno = 0;
	CHECK(prctl(PR_SET_PDEATHSIG, 65) == -1 && errno == EINVAL,
		"signal 65");
	CHECK(get_pdeathsig() == SIGUSR2, "after EINVAL %d", get_pdeathsig());
	CHECK(prctl(PR_SET_PDEATHSIG, 0) == 0, "clear");
	CHECK(get_pdeathsig() == 0, "cleared %d", get_pdeathsig());
	printf("get\n");
}


static void
test_fork(void)
{
	CHECK(prctl(PR_SET_PDEATHSIG, SIGUSR2) == 0, "PR_SET_PDEATHSIG");
	pid_t child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0)
		_exit(get_pdeathsig() == 0 ? 0 : 1);
	int status;
	CHECK(waitpid(child, &status, 0) == child, "waitpid");
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"the child inherited it (status %#x)", status);
	CHECK(prctl(PR_SET_PDEATHSIG, 0) == 0, "clear");
	printf("fork\n");
}


static void
test_exec(const char* self)
{
	pid_t child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		if (prctl(PR_SET_PDEATHSIG, SIGUSR2) != 0)
			_exit(2);
		execl(self, self, "--print-pdeathsig", (char*)NULL);
		_exit(3);
	}
	int status;
	CHECK(waitpid(child, &status, 0) == child, "waitpid");
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == SIGUSR2,
		"after exec (status %#x, want exit %d)", status, SIGUSR2);
	printf("exec\n");
}


static volatile sig_atomic_t sGotSignal;


static void
handler(int signal)
{
	sGotSignal = signal;
}


static void
test_death(void)
{
	// this process -> middle -> child; middle ends, child must get SIGUSR1
	int pipeFds[2];
	CHECK(pipe(pipeFds) == 0, "pipe");
	pid_t middle = fork();
	CHECK(middle >= 0, "fork");
	if (middle == 0) {
		int ready[2];
		if (pipe(ready) != 0)
			_exit(2);
		pid_t child = fork();
		if (child < 0)
			_exit(3);
		if (child == 0) {
			close(ready[0]);
			struct sigaction action;
			memset(&action, 0, sizeof(action));
			action.sa_handler = handler;
			sigaction(SIGUSR1, &action, NULL);
			char result = 'n';
			if (prctl(PR_SET_PDEATHSIG, SIGUSR1) == 0) {
				close(ready[1]);
					// tells the middle process to end
				for (int i = 0; i < 500 && sGotSignal == 0; i++) {
					struct timespec delay = { 0, 10 * 1000 * 1000 };
					nanosleep(&delay, NULL);
				}
				result = sGotSignal == SIGUSR1 ? 'y' : 'n';
			}
			write(pipeFds[1], &result, 1);
			_exit(0);
		}
		close(ready[1]);
		char byte;
		read(ready[0], &byte, 1);
			// returns at EOF, once the child has set its signal
		_exit(0);
	}
	close(pipeFds[1]);
	int status;
	CHECK(waitpid(middle, &status, 0) == middle, "waitpid");
	char result = 0;
	CHECK(read(pipeFds[0], &result, 1) == 1, "the child's answer");
	CHECK(result == 'y', "the child got no SIGUSR1 when its parent ended");
	close(pipeFds[0]);
	printf("death\n");
}


int
main(int argc, char** argv)
{
	if (argc > 1 && strcmp(argv[1], "--print-pdeathsig") == 0)
		return get_pdeathsig();

	setvbuf(stdout, NULL, _IONBF, 0);
	test_get();
	test_fork();
	test_exec(argv[0]);
	test_death();
	printf("ok\n");
	return 0;
}

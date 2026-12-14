/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * Which numbers kill() and rt_sigqueueinfo() reach under Renguin (static
 * glibc program; batch 20, found through LTP rt_sigtimedwait01 and
 * rt_sigqueueinfo01). Both were ESRCH before. One line per part that
 * worked, then "ok".
 *
 *  zombie   kill() and sigqueue() to a child that has ended and not been
 *           waited for answer 0 (Linux reaches the zombie); after the wait
 *           the number is ESRCH
 *  thread   rt_sigqueueinfo() with a thread's number (not the process's)
 *           reaches the thread's process, with the value it carries
 */

#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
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


static void
test_zombie(void)
{
	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGCHLD);
	sigprocmask(SIG_BLOCK, &mask, NULL);

	pid_t child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0)
		_exit(7);

	// the child is a zombie once waitid(WNOWAIT) sees it
	siginfo_t info;
	memset(&info, 0, sizeof(info));
	CHECK(waitid(P_PID, child, &info, WEXITED | WNOWAIT) == 0, "waitid");
	CHECK(kill(child, SIGTERM) == 0, "kill() of a zombie");
	CHECK(kill(child, 0) == 0, "kill(0) of a zombie");
	union sigval value = { .sival_int = 1 };
	CHECK(sigqueue(child, SIGUSR1, value) == 0, "sigqueue() of a zombie");

	int status;
	CHECK(waitpid(child, &status, 0) == child, "waitpid");
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 7,
		"status %#x (the signals changed it)", status);
	errno = 0;
	CHECK(kill(child, SIGTERM) == -1 && errno == ESRCH,
		"kill() after the wait");
	sigprocmask(SIG_UNBLOCK, &mask, NULL);
	printf("zombie\n");
}


static volatile sig_atomic_t sValue;
static pid_t sThreadId;
static pthread_mutex_t sLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sCondition = PTHREAD_COND_INITIALIZER;
static int sDone;


static void
handler(int signal, siginfo_t* info, void* context)
{
	(void)signal;
	(void)context;
	sValue = info->si_value.sival_int;
}


static void*
thread_main(void* argument)
{
	(void)argument;
	pthread_mutex_lock(&sLock);
	sThreadId = (pid_t)syscall(SYS_gettid);
	pthread_cond_broadcast(&sCondition);
	while (!sDone)
		pthread_cond_wait(&sCondition, &sLock);
	pthread_mutex_unlock(&sLock);
	return NULL;
}


static void
test_thread(void)
{
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = handler;
	action.sa_flags = SA_SIGINFO;
	CHECK(sigaction(SIGUSR1, &action, NULL) == 0, "sigaction");

	pthread_t thread;
	CHECK(pthread_create(&thread, NULL, thread_main, NULL) == 0,
		"pthread_create");
	pthread_mutex_lock(&sLock);
	while (sThreadId == 0)
		pthread_cond_wait(&sCondition, &sLock);
	pthread_mutex_unlock(&sLock);
	CHECK(sThreadId != getpid(), "the thread has the process's number");

	siginfo_t info;
	memset(&info, 0, sizeof(info));
	info.si_signo = SIGUSR1;
	info.si_code = SI_QUEUE;
	info.si_pid = getpid();
	info.si_uid = getuid();
	info.si_value.sival_int = 4242;
	CHECK(syscall(SYS_rt_sigqueueinfo, sThreadId, SIGUSR1, &info) == 0,
		"rt_sigqueueinfo() with a thread's number");
	for (int i = 0; i < 200 && sValue == 0; i++)
		usleep(10000);
	CHECK(sValue == 4242, "value %d", (int)sValue);

	pthread_mutex_lock(&sLock);
	sDone = 1;
	pthread_cond_broadcast(&sCondition);
	pthread_mutex_unlock(&sLock);
	pthread_join(thread, NULL);
	printf("thread\n");
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	test_zombie();
	test_thread();
	printf("ok\n");
	return 0;
}

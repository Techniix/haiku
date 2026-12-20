/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * R20: Renguin's performance numbers (docs/design/renguin-completion.md,
 * R20), measured by a static glibc program under Renguin. Each is the median
 * of kBatches batches, so that a QEMU host's hiccups do not decide it:
 *   getpid_ns   one getpid() system call (glibc does not cache it), the
 *               cost of a trip through Renguin's dispatch
 *   futex_ns    a futex wake-to-run round trip between two threads: each
 *               wakes the other and waits (FUTEX_WAKE, FUTEX_WAIT)
 *   epoll_ns    an epoll round trip between two threads: an eventfd write
 *               that the other side's epoll_wait() returns for, both ways
 *   spawn_us    fork() and execve() of a dynamic program (the Linux root's
 *               /bin/true: busybox with musl's dynamic loader) to its exit
 * One line per number, "<name> <value>", then "ok".
 */

#define _GNU_SOURCE
#include <errno.h>
#include <linux/futex.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>


#define kBatches 7


static uint64_t
now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ULL + ts.tv_nsec;
}


static int
compare(const void* a, const void* b)
{
	uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
	return x < y ? -1 : x > y;
}


static uint64_t
median(uint64_t* values)
{
	qsort(values, kBatches, sizeof(values[0]), compare);
	return values[kBatches / 2];
}


// #pragma mark - getpid


static uint64_t
bench_getpid(void)
{
	const int count = 20000;
	uint64_t results[kBatches];
	for (int batch = 0; batch < kBatches; batch++) {
		uint64_t start = now_ns();
		for (int i = 0; i < count; i++)
			syscall(SYS_getpid);
		results[batch] = (now_ns() - start) / count;
	}
	return median(results);
}


// #pragma mark - futex


static atomic_int sTurn;
static int sRounds;


static void
futex_wait(atomic_int* word, int value)
{
	while (atomic_load(word) == value)
		syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, value, NULL, NULL, 0);
}


static void
futex_wake(atomic_int* word)
{
	syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
}


static void*
futex_partner(void* unused)
{
	for (int i = 0; i < sRounds; i++) {
		futex_wait(&sTurn, 0);
		atomic_store(&sTurn, 0);
		futex_wake(&sTurn);
	}
	return NULL;
}


static uint64_t
bench_futex(void)
{
	const int rounds = 2000;
	uint64_t results[kBatches];
	for (int batch = 0; batch < kBatches; batch++) {
		sRounds = rounds;
		atomic_store(&sTurn, 0);
		pthread_t thread;
		if (pthread_create(&thread, NULL, futex_partner, NULL) != 0)
			return 0;
		uint64_t start = now_ns();
		for (int i = 0; i < rounds; i++) {
			atomic_store(&sTurn, 1);
			futex_wake(&sTurn);
			futex_wait(&sTurn, 1);
		}
		results[batch] = (now_ns() - start) / rounds;
		pthread_join(thread, NULL);
	}
	return median(results);
}


// #pragma mark - epoll


struct epoll_side {
	int	epoll;
	int	in;		// the eventfd this side waits for
	int	out;	// the eventfd it signals
	int	rounds;
};


static int
epoll_side_init(struct epoll_side* side, int in, int out, int rounds)
{
	side->epoll = epoll_create1(EPOLL_CLOEXEC);
	side->in = in;
	side->out = out;
	side->rounds = rounds;
	struct epoll_event event = { .events = EPOLLIN, .data.fd = in };
	return side->epoll >= 0
		&& epoll_ctl(side->epoll, EPOLL_CTL_ADD, in, &event) == 0 ? 0 : -1;
}


static void
epoll_receive(const struct epoll_side* side)
{
	struct epoll_event event;
	while (epoll_wait(side->epoll, &event, 1, -1) != 1)
		;
	uint64_t value;
	if (read(side->in, &value, sizeof(value)) != sizeof(value))
		abort();
}


static void
epoll_send(const struct epoll_side* side)
{
	uint64_t one = 1;
	if (write(side->out, &one, sizeof(one)) != sizeof(one))
		abort();
}


static void*
epoll_partner(void* data)
{
	const struct epoll_side* side = data;
	for (int i = 0; i < side->rounds; i++) {
		epoll_receive(side);
		epoll_send(side);
	}
	return NULL;
}


static uint64_t
bench_epoll(void)
{
	const int rounds = 2000;
	int ping = eventfd(0, EFD_CLOEXEC);
	int pong = eventfd(0, EFD_CLOEXEC);
	struct epoll_side mine, theirs;
	if (ping < 0 || pong < 0 || epoll_side_init(&mine, pong, ping, rounds) != 0
		|| epoll_side_init(&theirs, ping, pong, rounds) != 0) {
		return 0;
	}
	uint64_t results[kBatches];
	for (int batch = 0; batch < kBatches; batch++) {
		pthread_t thread;
		if (pthread_create(&thread, NULL, epoll_partner, &theirs) != 0)
			return 0;
		uint64_t start = now_ns();
		for (int i = 0; i < rounds; i++) {
			epoll_send(&mine);
			epoll_receive(&mine);
		}
		results[batch] = (now_ns() - start) / rounds;
		pthread_join(thread, NULL);
	}
	return median(results);
}


// #pragma mark - spawn


static uint64_t
bench_spawn(void)
{
	const int count = 10;
	uint64_t results[kBatches];
	for (int batch = 0; batch < kBatches; batch++) {
		uint64_t start = now_ns();
		for (int i = 0; i < count; i++) {
			pid_t child = fork();
			if (child == 0) {
				char* argv[] = { "true", NULL };
				char* envp[] = { NULL };
				execve("/bin/true", argv, envp);
				_exit(127);
			}
			int status;
			if (child < 0 || waitpid(child, &status, 0) != child
				|| !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
				return 0;
			}
		}
		results[batch] = (now_ns() - start) / count / 1000;
	}
	return median(results);
}


int
main(void)
{
	uint64_t getpidNs = bench_getpid();
	uint64_t futexNs = bench_futex();
	uint64_t epollNs = bench_epoll();
	uint64_t spawnUs = bench_spawn();
	printf("getpid_ns %llu\n", (unsigned long long)getpidNs);
	printf("futex_ns %llu\n", (unsigned long long)futexNs);
	printf("epoll_ns %llu\n", (unsigned long long)epollNs);
	printf("spawn_us %llu\n", (unsigned long long)spawnUs);
	if (getpidNs == 0 || futexNs == 0 || epollNs == 0 || spawnUs == 0)
		return 1;
	puts("ok");
	return 0;
}

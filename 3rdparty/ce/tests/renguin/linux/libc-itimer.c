/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * Interval timers on CPU time under Renguin (static glibc program; batch 20,
 * found through LTP getitimer01 and setitimer01). The bugs were in Haiku's
 * team CPU time timers (src/system/kernel/UserTimer.cpp), so native
 * programs had them too. One line per part that worked, then "ok".
 *
 *  unarmed  getitimer() of each timer before any setitimer() is all 0
 *           (ITIMER_VIRTUAL and ITIMER_PROF reported 1 us)
 *  old      setitimer() returns the previous value of an armed timer: its
 *           interval exactly, its remaining time no more than it was set to
 *           (both were 0 for ITIMER_VIRTUAL)
 *  virtual  ITIMER_VIRTUAL fires while the program uses CPU time (it never
 *           fired: the timer was not in the team's list of polled timers)
 *  prof     a periodic ITIMER_PROF keeps firing while the program sleeps
 *           between bursts of work (the timer was dropped the first time no
 *           thread of the team was running)
 *  fired    a one-shot timer that fired reads as 0 again
 */

#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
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


static volatile sig_atomic_t sVirtual;
static volatile sig_atomic_t sProf;


static void
handler(int signal)
{
	if (signal == SIGVTALRM)
		sVirtual++;
	else if (signal == SIGPROF)
		sProf++;
}


static int
is_zero(const struct itimerval* value)
{
	return value->it_value.tv_sec == 0 && value->it_value.tv_usec == 0
		&& value->it_interval.tv_sec == 0 && value->it_interval.tv_usec == 0;
}


static double
cpu_seconds(void)
{
	struct timespec now;
	clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &now);
	return now.tv_sec + now.tv_nsec / 1e9;
}


static void
burn(double seconds)
{
	double end = cpu_seconds() + seconds;
	while (cpu_seconds() < end)
		;
}


static void
test_unarmed(void)
{
	static const int kWhich[] = { ITIMER_REAL, ITIMER_VIRTUAL, ITIMER_PROF };
	for (int i = 0; i < 3; i++) {
		struct itimerval value;
		memset(&value, 0xff, sizeof(value));
		CHECK(getitimer(kWhich[i], &value) == 0, "getitimer(%d)", kWhich[i]);
		CHECK(is_zero(&value), "timer %d unarmed: value %ld.%06ld interval "
			"%ld.%06ld", kWhich[i], (long)value.it_value.tv_sec,
			(long)value.it_value.tv_usec, (long)value.it_interval.tv_sec,
			(long)value.it_interval.tv_usec);
	}
	printf("unarmed\n");
}


static void
test_old(void)
{
	static const int kWhich[] = { ITIMER_REAL, ITIMER_VIRTUAL, ITIMER_PROF };
	for (int i = 0; i < 3; i++) {
		struct itimerval value = { { 9, 3 }, { 9, 3 } };
		CHECK(setitimer(kWhich[i], &value, NULL) == 0, "setitimer(%d)",
			kWhich[i]);
		struct itimerval next = { { 45, 21 }, { 45, 21 } };
		struct itimerval old;
		memset(&old, 0, sizeof(old));
		CHECK(setitimer(kWhich[i], &next, &old) == 0, "setitimer(%d) again",
			kWhich[i]);
		CHECK(old.it_interval.tv_sec == 9 && old.it_interval.tv_usec == 3,
			"timer %d: old interval %ld.%06ld", kWhich[i],
			(long)old.it_interval.tv_sec, (long)old.it_interval.tv_usec);
		CHECK(old.it_value.tv_sec <= 9
			&& (old.it_value.tv_sec > 0 || old.it_value.tv_usec > 0),
			"timer %d: old value %ld.%06ld", kWhich[i],
			(long)old.it_value.tv_sec, (long)old.it_value.tv_usec);
		struct itimerval off = { { 0, 0 }, { 0, 0 } };
		CHECK(setitimer(kWhich[i], &off, NULL) == 0, "disarm %d", kWhich[i]);
		struct itimerval now;
		CHECK(getitimer(kWhich[i], &now) == 0 && is_zero(&now),
			"timer %d disarmed", kWhich[i]);
	}
	printf("old\n");
}


static void
test_virtual(void)
{
	struct itimerval value = { { 0, 20000 }, { 0, 20000 } };
	CHECK(setitimer(ITIMER_VIRTUAL, &value, NULL) == 0, "setitimer");
	for (int i = 0; i < 300 && sVirtual < 3; i++)
		burn(0.01);
	struct itimerval off = { { 0, 0 }, { 0, 0 } };
	setitimer(ITIMER_VIRTUAL, &off, NULL);
	CHECK(sVirtual >= 3, "%d SIGVTALRM in up to 3 s of CPU time",
		(int)sVirtual);
	printf("virtual\n");
}


static void
test_prof(void)
{
	struct itimerval value = { { 0, 20000 }, { 0, 20000 } };
	CHECK(setitimer(ITIMER_PROF, &value, NULL) == 0, "setitimer");
	for (int i = 0; i < 150 && sProf < 5; i++) {
		burn(0.01);
		usleep(5000);
			// no thread of the team runs now
	}
	struct itimerval off = { { 0, 0 }, { 0, 0 } };
	setitimer(ITIMER_PROF, &off, NULL);
	CHECK(sProf >= 5, "%d SIGPROF in up to 1.5 s of CPU time with sleeps",
		(int)sProf);
	printf("prof\n");
}


static void
test_fired(void)
{
	int before = sProf;
	// { it_interval, it_value }: no interval, 10 ms
	struct itimerval value = { { 0, 0 }, { 0, 10000 } };
	CHECK(setitimer(ITIMER_PROF, &value, NULL) == 0, "setitimer");
	for (int i = 0; i < 100 && sProf == before; i++)
		burn(0.01);
	CHECK(sProf == before + 1, "the one-shot fired %d times",
		(int)(sProf - before));
	struct itimerval now;
	memset(&now, 0xff, sizeof(now));
	CHECK(getitimer(ITIMER_PROF, &now) == 0, "getitimer");
	CHECK(is_zero(&now), "after it fired: value %ld.%06ld",
		(long)now.it_value.tv_sec, (long)now.it_value.tv_usec);
	printf("fired\n");
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_handler = handler;
	action.sa_flags = SA_RESTART;
	sigaction(SIGVTALRM, &action, NULL);
	sigaction(SIGPROF, &action, NULL);

	test_unarmed();
	test_old();
	test_virtual();
	test_prof();
	test_fired();
	printf("ok\n");
	return 0;
}

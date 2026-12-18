/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	dup() of a descriptor that another thread closes at the same time
	(upstream Haiku c828ab397b, 448b7c87d5, de0a9cb5a0, found through
	RenkuOS #1095; Renga closes the same window in fcntl(F_DUPFD) and
	pidfd_getfd()).

	Each round makes a pipe; one thread closes its write end while another
	duplicates it. Either may win, but if the duplicate succeeds it must be
	a live write end: a byte written through it arrives at the read end.
	Before the fix, the duplicate could take a descriptor whose close hook
	had already run (open count 0 to 1), and closing the duplicate ran the
	close hook a second time. So each round also checks that once every
	write end is closed the read end sees end of file.

	  fd_dup_race.dup     the race through dup()
	  fd_dup_race.dupfd   the race through fcntl(F_DUPFD)
	  fd_dup_race.pidfd_getfd  the race through pidfd_getfd() on the
	                      team's own process descriptor
*/


#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/pidfd.h>
#include <unistd.h>

#include <OS.h>


#define SUITE "fd_dup_race"

static const int kRounds = 50000;
static const bigtime_t kMaxTime = 20000000;

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[512];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


// One worker thread duplicates; the main thread closes. Both spin on a
// round counter, and the close is delayed by a varying number of spins, so
// that the rounds sweep across the window inside dup().
static int32 sRound;
static int32 sDone;
static int sFD;
static int sDuplicate;
enum { kDup, kDupFD, kPidFDGetFD };
static int sMode;
static int sPidFD = -1;
static volatile bool sQuit;
static bool sOneCPU;


static inline void
spin(int count)
{
	for (volatile int i = 0; i < count; i++)
		;
}


static void*
duplicate(void*)
{
	int32 seen = 0;
	while (!sQuit) {
		int32 round = atomic_get(&sRound);
		if (round == seen) {
			// with one CPU the main thread must get to run
			if (sOneCPU)
				sched_yield();
			continue;
		}
		seen = round;
		sDuplicate = sMode == kDup ? dup(sFD)
			: sMode == kDupFD ? fcntl(sFD, F_DUPFD, 0)
			: pidfd_getfd(sPidFD, sFD, 0);
		atomic_set(&sDone, round);
	}
	return NULL;
}


static void
race(const char* name, int mode)
{
	int won = 0;
	int lost = 0;
	int dead = 0;
	int firstDead = -1;
	char detail[128] = "";
	int noEOF = 0;
	int firstNoEOF = -1;
	char eofDetail[128] = "";
	sMode = mode;
	system_info info;
	get_system_info(&info);
	sOneCPU = info.cpu_count < 2;
	sQuit = false;
	atomic_set(&sRound, 0);
	atomic_set(&sDone, 0);
	pthread_t thread;
	pthread_create(&thread, NULL, duplicate, NULL);

	bigtime_t start = system_time();
	int rounds = 0;
	for (int i = 1; i <= kRounds; i++) {
		// a slow machine (one CPU) stops early; the race needs no more
		if (system_time() - start > kMaxTime)
			break;
		rounds++;
		int fds[2];
		if (pipe(fds) != 0) {
			snprintf(detail, sizeof(detail), "pipe(): %s", strerror(errno));
			break;
		}
		fcntl(fds[0], F_SETFL, O_NONBLOCK);
		sFD = fds[1];
		sDuplicate = -1;

		atomic_set(&sRound, i);
		spin(i % 400);
		close(fds[1]);
		while (atomic_get(&sDone) != i) {
			if (sOneCPU)
				sched_yield();
		}

		if (sDuplicate < 0) {
			lost++;
		} else {
			won++;
			char byte = 'x';
			char got = 0;
			ssize_t written = write(sDuplicate, &byte, 1);
			ssize_t bytesRead = read(fds[0], &got, 1);
			if (written != 1 || bytesRead != 1 || got != 'x') {
				if (dead++ == 0) {
					firstDead = i;
					snprintf(detail, sizeof(detail), "write %zd, read %zd (%s)",
						written, bytesRead, bytesRead == 0 ? "end of file"
							: bytesRead < 0 ? "error" : "ok");
				}
			}
			close(sDuplicate);
		}
		// every write end is closed now: the read end must see end of file
		// (a close hook run twice leaves the pipe's writer count wrong)
		char rest;
		ssize_t last = read(fds[0], &rest, 1);
		if (last != 0) {
			if (noEOF++ == 0) {
				firstNoEOF = i;
				snprintf(eofDetail, sizeof(eofDetail), "read %zd (%s)", last,
					last < 0 ? strerror(errno) : "data");
			}
		}
		close(fds[0]);
	}
	sQuit = true;
	atomic_add(&sRound, 1);
	pthread_join(thread, NULL);

	// with one CPU the threads take turns, and one side may always win
	bool several = !sOneCPU;
	report(name, dead == 0 && noEOF == 0 && won + lost == rounds
			&& (!several || (won > 0 && lost > 0)),
		"%d rounds in %.1f s: the duplicate won %d, the close won %d (%s); "
		"%d duplicates were dead write ends, %d pipes showed no end of "
		"file once every write end was closed (want 0 and 0)%s%s%s%s",
		won + lost, (system_time() - start) / 1e6, won, lost,
		several ? "want both" : "one CPU: either", dead, noEOF,
		dead > 0 ? "; the first dead: " : "", detail,
		noEOF > 0 ? "; the first without end of file: " : "", eofDetail);
	if (firstNoEOF >= 0)
		printf("first pipe without end of file in round %d\n", firstNoEOF);
	if (firstDead >= 0)
		printf("first dead duplicate in round %d\n", firstDead);
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);
	race("dup", kDup);
	race("dupfd", kDupFD);
	sPidFD = pidfd_open(getpid(), 0);
	if (sPidFD < 0) {
		report("pidfd_getfd", false, "pidfd_open(self): %s", strerror(errno));
	} else
		race("pidfd_getfd", kPidFDGetFD);
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

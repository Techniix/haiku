/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * i386 layouts of the time, limit and process calls (batch 18, roadmap
 * R13b PR 3), without libc. One line per check, then "ok".
 *
 *  time32     time(), gettimeofday() and clock_gettime() with 32-bit
 *             fields agree; clock_getres() is 1 ns to 1 ms
 *  time64     clock_gettime64 and clock_getres_time64 (64-bit fields)
 *             agree with the 32-bit ones
 *  sleep      nanosleep, clock_nanosleep and clock_nanosleep_time64 with
 *             their timespecs; a bad tv_nsec is EINVAL
 *  itimer     setitimer and getitimer with i386 itimervals
 *  rlimit     ugetrlimit and setrlimit (32-bit, infinity 0xffffffff), the
 *             old getrlimit (infinity 0x7fffffff) and prlimit64
 *  rusage     getrusage and wait4 fill the 72-byte i386 struct rusage
 *  sysinfo    the i386 struct sysinfo (64 bytes, 32-bit counts)
 *  times      times() fills four 32-bit clock_t
 */

#include "sys32.h"

struct itimerval32 {
	struct timeval32	interval;
	struct timeval32	value;
};

struct rlimit32 {
	u32		cur;
	u32		max;
};

struct rlimit64 {
	u64		cur;
	u64		max;
};

struct rusage32 {
	struct timeval32	utime;
	struct timeval32	stime;
	int		rest[14];
};

struct sysinfo32 {
	int		uptime;
	u32		loads[3];
	u32		totalram, freeram, sharedram, bufferram, totalswap, freeswap;
	u16		procs, pad;
	u32		totalhigh, freehigh, mem_unit;
	char	f[8];
};

static int
time32_check(void)
{
	struct timespec32 now = { 0, 0 };
	struct timeval32 tv = { 0, 0 };
	int t = 0;
	long result = call1(NR_time, &t);
	if (result <= 1600000000 || t != result)
		return 1;
	if (call2(NR_gettimeofday, &tv, 0) != 0 || tv.tv_sec < t
		|| tv.tv_sec > t + 5 || tv.tv_usec < 0 || tv.tv_usec >= 1000000)
		return 2;
	if (call2(NR_clock_gettime, 0, &now) != 0 || now.tv_sec < t
		|| now.tv_sec > t + 5 || now.tv_nsec < 0 || now.tv_nsec >= 1000000000)
		return 3;
	struct timespec32 mono1, mono2;
	if (call2(NR_clock_gettime, 1, &mono1) != 0
		|| call2(NR_clock_gettime, 1, &mono2) != 0
		|| mono2.tv_sec < mono1.tv_sec)
		return 4;
	struct timespec32 res = { -1, -1 };
	if (call2(NR_clock_getres, 1, &res) != 0 || res.tv_sec != 0
		|| res.tv_nsec < 1 || res.tv_nsec > 1000000)
		return 5;
	if (call2(NR_clock_gettime, 0, 4) != -14)
		return 6;
	return 0;
}

static int
time64_check(void)
{
	struct timespec64 now;
	memset(&now, 0xaa, sizeof(now));
	if (call2(NR_clock_gettime64, 0, &now) != 0)
		return 1;
	int t = call1(NR_time, 0);
	if (now.tv_sec < t - 5 || now.tv_sec > t + 5 || now.tv_nsec < 0
		|| now.tv_nsec >= 1000000000)
		return 2;
	struct timespec64 res;
	memset(&res, 0xaa, sizeof(res));
	if (call2(NR_clock_getres64, 1, &res) != 0 || res.tv_sec != 0
		|| res.tv_nsec < 1)
		return 3;
	return 0;
}

static int
sleep_check(void)
{
	struct timespec32 before, after;
	call2(NR_clock_gettime, 1, &before);
	struct timespec32 request = { 0, 30000000 };
	if (call2(NR_nanosleep, &request, 0) != 0)
		return 1;
	if (call4(NR_clock_nanosleep, 1, 0, &request, 0) != 0)
		return 2;
	struct timespec64 request64 = { 0, 30000000 };
	if (call4(NR_clock_nanosleep64, 1, 0, &request64, 0) != 0)
		return 3;
	call2(NR_clock_gettime, 1, &after);
	long long elapsed = (long long)(after.tv_sec - before.tv_sec)
		* 1000000000LL + after.tv_nsec - before.tv_nsec;
	if (elapsed < 85000000LL || elapsed > 5000000000LL)
		return 4;
	struct timespec32 bad = { 0, 1000000000 };
	if (call2(NR_nanosleep, &bad, 0) != -22)
		return 5;
	return 0;
}

static int
itimer_check(void)
{
	struct itimerval32 value = { { 0, 0 }, { 100, 0 } };
	struct itimerval32 old;
	memset(&old, 0xaa, sizeof(old));
	/* ITIMER_REAL: 100 s, no interval */
	if (call3(NR_setitimer, 0, &value, &old) != 0 || old.value.tv_sec != 0
		|| old.value.tv_usec != 0)
		return 1;
	struct itimerval32 now;
	memset(&now, 0xaa, sizeof(now));
	if (call2(NR_getitimer, 0, &now) != 0 || now.value.tv_sec < 98
		|| now.value.tv_sec > 100 || now.interval.tv_sec != 0)
		return 2;
	struct itimerval32 off = { { 0, 0 }, { 0, 0 } };
	if (call3(NR_setitimer, 0, &off, 0) != 0)
		return 3;
	return 0;
}

static int
rlimit_check(void)
{
	/* RLIMIT_NOFILE */
	struct rlimit32 limit;
	memset(&limit, 0xaa, sizeof(limit));
	if (call2(NR_ugetrlimit, 7, &limit) != 0 || limit.cur == 0
		|| limit.cur == 0xaaaaaaaa || limit.cur > limit.max)
		return 1;
	struct rlimit32 lower = { limit.cur > 64 ? 64 : limit.cur, limit.max };
	if (call2(NR_setrlimit, 7, &lower) != 0)
		return 2;
	struct rlimit64 wide;
	if (call4(NR_prlimit64, 0, 7, 0, &wide) != 0 || wide.cur != lower.cur)
		return 3;
	/* RLIMIT_CORE set to infinity reads back as infinity */
	struct rlimit32 core;
	if (call2(NR_ugetrlimit, 4, &core) != 0)
		return 4;
	if (core.max == 0xffffffffu) {
		struct rlimit32 unlimited = { 0xffffffffu, 0xffffffffu };
		if (call2(NR_setrlimit, 4, &unlimited) != 0)
			return 5;
		if (call4(NR_prlimit64, 0, 4, 0, &wide) != 0
			|| wide.cur != ~0ULL)
			return 6;
		struct rlimit32 old;
		if (call2(NR_old_getrlimit, 4, &old) != 0 || old.cur != 0x7fffffff)
			return 7;
	}
	return 0;
}

static int
rusage_check(void)
{
	struct rusage32 usage;
	memset(&usage, 0xaa, sizeof(usage));
	if (sizeof(usage) != 72)
		return 1;
	if (call2(NR_getrusage, 0, &usage) != 0
		|| usage.utime.tv_usec < 0 || usage.utime.tv_usec >= 1000000
		|| usage.stime.tv_usec < 0 || usage.stime.tv_usec >= 1000000)
		return 2;
	/* maxrss is the first word after the times */
	if (usage.rest[0] == (int)0xaaaaaaaa)
		return 3;
	long child = call0(NR_fork);
	if (child == 0)
		quit(7);
	if (child < 0)
		return 4;
	int status = 0;
	struct rusage32 childUsage;
	memset(&childUsage, 0xaa, sizeof(childUsage));
	/* pid -1: sign-extended, any child */
	if (call4(NR_wait4, -1, &status, 0, &childUsage) != child
		|| status != (7 << 8) || childUsage.utime.tv_usec < 0
		|| childUsage.utime.tv_usec >= 1000000)
		return 5;
	return 0;
}

static int
sysinfo_check(void)
{
	struct sysinfo32 info;
	memset(&info, 0xaa, sizeof(info));
	if (sizeof(info) != 64)
		return 1;
	if (call1(NR_sysinfo, &info) != 0)
		return 2;
	if (info.uptime <= 0 || info.totalram == 0 || info.mem_unit == 0
		|| info.procs == 0 || info.freeram > info.totalram
		|| info.f[0] != 0)
		return 3;
	return 0;
}

static int
times_check(void)
{
	int buffer[5];
	memset(buffer, 0xaa, sizeof(buffer));
	long ticks = call1(NR_times, buffer);
	if (ticks == -14 || buffer[0] < 0 || buffer[3] < 0
		|| buffer[4] != (int)0xaaaaaaaa)
		return 1;
	return 0;
}

void
start(unsigned long* stack)
{
	(void)stack;
	check("time32", time32_check());
	check("time64", time64_check());
	check("sleep", sleep_check());
	check("itimer", itimer_check());
	check("rlimit", rlimit_check());
	check("rusage", rusage_check());
	check("sysinfo", sysinfo_check());
	check("times", times_check());
	say("ok");
	quit(0);
}

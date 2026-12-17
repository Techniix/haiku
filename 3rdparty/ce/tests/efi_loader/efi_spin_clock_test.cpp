/*
 * Copyright 2026, Techniix. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


/*!	Relay M-32: the EFI loader divided by the HPET's period while it
	started the other CPUs, after ExitBootServices. VirtualBox's default VM
	has no HPET, so the period read 0 and the loader stopped with #DE. The
	loader now chooses its clock first (spin_clock.h): the HPET only with a
	valid period and a counter that moves, else the TSC, else a pause loop.

	- spin_clock_choose: every case, including no HPET, a period of 0, a
	  period over the specification's limit, a counter that does not move,
	  and a TSC that does not move.
	- spin_clock_waits: the wait lengths, rounded up, never from a
	  division by an unchecked value.
	- boot: when the EFI loader started other CPUs, it said which clock it
	  used (the HPET, or with --no-hpet the TSC), and every CPU ran.
*/


#include <OS.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spin_clock.h"


#define SUITE "efi_spin_clock"

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[400];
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


static void
choose_checks()
{
	struct {
		const char*	name;
		bool		present;
		uint64		period;
		uint64		delta;
		uint64		tsc;
		spin_clock	expected;
	} kCases[] = {
		// QEMU's HPET: 10 ns
		{ "a working HPET", true, 10000000, 100000, 2000000, SPIN_CLOCK_HPET },
		{ "no HPET (VirtualBox)", false, 0, 0, 2000000, SPIN_CLOCK_TSC },
		{ "an HPET with period 0", true, 0, 0, 2000000, SPIN_CLOCK_TSC },
		{ "a period over 100 ns", true, HPET_MAX_PERIOD + 1, 100, 2000000,
			SPIN_CLOCK_TSC },
		{ "the longest valid period", true, HPET_MAX_PERIOD, 10, 2000000,
			SPIN_CLOCK_HPET },
		{ "a counter that does not move", true, 10000000, 0, 2000000,
			SPIN_CLOCK_TSC },
		{ "no HPET and a TSC that does not move", false, 0, 0, 0,
			SPIN_CLOCK_PAUSE },
		{ "period 0 and a TSC that does not move", true, 0, 0, 0,
			SPIN_CLOCK_PAUSE },
	};
	int wrong = 0;
	for (size_t i = 0; i < sizeof(kCases) / sizeof(kCases[0]); i++) {
		spin_clock got = spin_clock_choose(kCases[i].present,
			kCases[i].period, kCases[i].delta, kCases[i].tsc);
		if (got != kCases[i].expected) {
			printf("CE-INFO %s.choose: %s: got %d, expected %d\n", SUITE,
				kCases[i].name, got, kCases[i].expected);
			wrong++;
		}
	}
	report("choose", wrong == 0, "%d of %d cases wrong", wrong,
		(int)(sizeof(kCases) / sizeof(kCases[0])));
}


static void
wait_checks()
{
	// the loader's waits: 200 us after INIT and STARTUP, 10 ms between
	uint64 hpet200 = spin_clock_hpet_ticks(200, 10000000);
	uint64 hpet10ms = spin_clock_hpet_ticks(10000, 69841279);
		// a 14.318 MHz HPET: 69.841279 ns
	uint64 hpetZero = spin_clock_hpet_ticks(200, 0);
	uint64 hpetOver = spin_clock_hpet_ticks(200, HPET_MAX_PERIOD + 1);
	uint64 tsc200 = spin_clock_tsc_ticks(200, 2000000);
	uint64 tscRound = spin_clock_tsc_ticks(1, 1);
	uint64 pause200 = spin_clock_pause_count(200);
	report("waits", hpet200 == 20000 && hpet10ms == 143182
			&& hpetZero == 0 && hpetOver == 0 && tsc200 == 400000
			&& tscRound == 1 && pause200 == 1600000
			&& spin_clock_hpet_ticks(0, 10000000) == 0
			&& spin_clock_tsc_ticks(-5, 1000) == 0,
		"HPET 200 us at 10 ns: %llu (20000); 10 ms at 69.84 ns: %llu "
		"(143182); period 0: %llu, over the limit: %llu (0, no division); "
		"TSC 200 us at 2 GHz: %llu (400000); 1 us at 1 tick/ms: %llu "
		"(rounded up to 1); pauses for 200 us: %llu (1600000)",
		(unsigned long long)hpet200, (unsigned long long)hpet10ms,
		(unsigned long long)hpetZero, (unsigned long long)hpetOver,
		(unsigned long long)tsc200, (unsigned long long)tscRound,
		(unsigned long long)pause200);
}


static void
boot_check()
{
	// the loader's output is copied into the syslog at the kernel's start;
	// read it here: the minimum image has no grep
	char line[512] = "";
	const char* kPaths[] = { "/boot/system/var/log/syslog",
		"/var/log/syslog" };
	int smpLines = 0;
	for (size_t i = 0; i < 2 && line[0] == '\0'; i++) {
		FILE* file = fopen(kPaths[i], "r");
		if (file == NULL)
			continue;
		char buffer[1024];
		while (fgets(buffer, sizeof(buffer), file) != NULL) {
			if (strstr(buffer, "smp:") != NULL)
				smpLines++;
			if (strstr(buffer, "smp: no usable HPET") != NULL
				|| strstr(buffer, "smp: WARNING: neither") != NULL
				|| strstr(buffer, "smp: CPU start-up waits use the HPET")
					!= NULL)
				strlcpy(line, buffer, sizeof(line));
		}
		fclose(file);
	}
	line[strcspn(line, "\n")] = '\0';

	system_info info;
	get_system_info(&info);
	int32 running = 0;
	cpu_info cpus[64];
	uint32 count = info.cpu_count < 64 ? info.cpu_count : 64;
	if (get_cpu_info(0, count, cpus) == B_OK) {
		for (uint32 i = 0; i < count; i++) {
			if (cpus[i].active_time > 0)
				running++;
		}
	}

	if (line[0] == '\0') {
		printf("CE-INFO %s.boot: %d smp lines in the syslog\n", SUITE,
			smpLines);
		printf("CE-INFO %s.boot: the loader did not start other CPUs (one "
			"CPU, or BIOS): nothing to check; %" B_PRIu32 " CPU(s)\n", SUITE,
			info.cpu_count);
		return;
	}
	report("boot", info.cpu_count >= 2 && running == (int32)info.cpu_count,
		"loader: \"%s\"; %" B_PRIu32 " CPUs, %" B_PRId32 " ran", line,
		info.cpu_count, running);
}


int
main()
{
	choose_checks();
	wait_checks();
	boot_check();
	return sFailures == 0 ? 0 : 1;
}

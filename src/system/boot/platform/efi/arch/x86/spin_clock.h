/*
 * Copyright 2026, Techniix. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef EFI_X86_SPIN_CLOCK_H
#define EFI_X86_SPIN_CLOCK_H


/*!	The clock the EFI loader waits with while it starts the other CPUs,
	after ExitBootServices (relay M-32). Firmware's Stall() is gone by
	then. The HPET needs no calibration, but some machines have none, or
	one that reports a period of 0 (VirtualBox: the loader divided by it,
	#DE). The choice is made before ExitBootServices, while Stall() still
	works; no wait divides by a value that was not checked first.

	Pure functions, so a test can check every case (spin_clock_test).
*/


#include <SupportDefs.h>

#include <arch/x86/arch_hpet.h>


enum spin_clock {
	SPIN_CLOCK_HPET,		// the HPET's counter
	SPIN_CLOCK_TSC,			// the TSC, calibrated against Stall()
	SPIN_CLOCK_PAUSE		// neither ticks: a pause loop, long enough for
							// any CPU
};


/*!	\a hpetPresent: the ACPI table names an HPET; \a hpetPeriod: its
	period register; \a hpetDelta: how far its counter moved during a
	Stall() of 1 ms (0 when not measured); \a tscTicksPerMs: the TSC's
	ticks during a Stall() of 1 ms (0 when it did not move).
*/
static inline spin_clock
spin_clock_choose(bool hpetPresent, uint64 hpetPeriod, uint64 hpetDelta,
	uint64 tscTicksPerMs)
{
	if (hpetPresent && HPET_PERIOD_VALID(hpetPeriod) && hpetDelta > 0)
		return SPIN_CLOCK_HPET;
	if (tscTicksPerMs > 0)
		return SPIN_CLOCK_TSC;
	return SPIN_CLOCK_PAUSE;
}


//! HPET ticks for \a microseconds; 0 for an invalid period.
static inline uint64
spin_clock_hpet_ticks(bigtime_t microseconds, uint64 period)
{
	if (microseconds <= 0 || !HPET_PERIOD_VALID(period))
		return 0;
	// microseconds up to about 18 seconds fit: 1.8e7 * 1e9 < 2^64
	return ((uint64)microseconds * 1000000000ULL + period - 1) / period;
}


//! TSC ticks for \a microseconds, rounded up.
static inline uint64
spin_clock_tsc_ticks(bigtime_t microseconds, uint64 ticksPerMs)
{
	if (microseconds <= 0)
		return 0;
	return ((uint64)microseconds * ticksPerMs + 999) / 1000;
}


/*!	Pause instructions for at least \a microseconds: a pause takes at
	least one cycle, and no x86 CPU runs above 8 GHz. On slower CPUs the
	wait is longer, which the CPU start-up sequence allows.
*/
static inline uint64
spin_clock_pause_count(bigtime_t microseconds)
{
	if (microseconds <= 0)
		return 0;
	return (uint64)microseconds * 8000;
}


#endif	// EFI_X86_SPIN_CLOCK_H

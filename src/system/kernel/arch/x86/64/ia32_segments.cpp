/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


/*!	Renga (batch 18, roadmap R13b PR 4): GDT TLS entries, LDTs and the FS
	and GS selectors of a foreign ABI's i386 threads. See ia32_segments.h
	for the rules; docs/design/renguin-security-model.md section 7 for the
	design and its deviations from Linux.

	Nothing here is copied: FreeBSD's Linuxulator keeps one %gs entry per
	thread and has no LDT for Linux programs, and Linux's code is GPL. The
	layout of the entries follows x86-64 Linux (GDT_ENTRY_TLS_MIN 12), a
	fact of the ABI that glibc reads back from %gs.
*/


#include <arch/x86/64/ia32_segments.h>

#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>

#include <cpu.h>
#include <smp.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <util/atomic.h>


static const uint64 kAccessed = 1ULL << 40;
static const uint64 kWritable = 1ULL << 41;
static const uint64 kCode = 1ULL << 43;
static const uint64 kCodeOrData = 1ULL << 44;
static const uint64 kDPLMask = 3ULL << 45;
static const uint64 kPresent = 1ULL << 47;
static const uint64 kLong = 1ULL << 53;
static const uint64 kDefault32 = 1ULL << 54;

// What a cleared entry holds once it was in use: a present, writable,
// 32-bit data segment of DPL 3, one byte at address 0. Loadable, so that a
// selector naming it (in SS, too) can never make IRET or a selector load
// fault in ring 0; any access through it faults in user mode.
static const uint64 kCleared = kAccessed | kWritable | kCodeOrData | kDPLMask
	| kPresent | kDefault32;

static const size_t kLDTSize = IA32_LDT_ENTRY_COUNT * sizeof(uint64);

struct cpu_ia32_state {
	bool			tls_loaded;		// the GDT TLS entries are not null
	const uint64*	ldt;			// the LDT loaded
} _ALIGNED(16);

static cpu_ia32_state sCPUState[SMP_MAX_CPUS];


static inline bool
is_cleared(uint64 descriptor)
{
	return (descriptor | kAccessed) == kCleared;
}


/*!	Loads FS and GS in ring 0 (interrupts disabled). A GS load changes the
	GS base, which is the kernel's here: SWAPGS before and after, so that
	the new base becomes the user one (KERNEL_GS_BASE). The selectors must
	have been checked: a bad one would fault in ring 0.
*/
static inline void
load_fs_gs(uint16 fs, uint16 gs)
{
	asm volatile("movw %w0, %%fs" : : "r"(fs) : "memory");
	asm volatile("swapgs; movw %w0, %%gs; swapgs" : : "r"(gs) : "memory");
}


static inline void
load_tls(int cpu, const Thread* thread)
{
	for (unsigned slot = 0; slot < IA32_TLS_SEGMENT_COUNT; slot++) {
		x86_64_set_ia32_tls_descriptor(cpu, slot,
			thread->arch_info.ia32_tls[slot]);
	}
	sCPUState[cpu].tls_loaded = true;
}


static inline void
clear_tls(int cpu)
{
	if (!sCPUState[cpu].tls_loaded)
		return;
	for (unsigned slot = 0; slot < IA32_TLS_SEGMENT_COUNT; slot++)
		x86_64_set_ia32_tls_descriptor(cpu, slot, 0);
	sCPUState[cpu].tls_loaded = false;
}


static inline void
set_ldt(int cpu, const uint64* ldt)
{
	if (sCPUState[cpu].ldt == ldt)
		return;
	x86_64_load_ldt(cpu, ldt, kLDTSize);
	sCPUState[cpu].ldt = ldt;
}


static inline const uint64*
team_ldt(Team* team)
{
	return atomic_pointer_get(&team->arch_info.ldt);
}


//	#pragma mark - checks


/*!	The only descriptors an i386 program may have in a GDT TLS entry or its
	LDT: present, code/data (not system), DPL 3, data (not code), writable,
	32-bit (D/B set; no 16-bit stack segment, which would need espfix), not
	64-bit (no L bit). Base and limit are 32-bit fields: below 4 GiB.
*/
bool
x86_ia32_descriptor_valid(uint64 descriptor)
{
	const uint64 required = kPresent | kCodeOrData | kDPLMask | kWritable
		| kDefault32;
	return (descriptor & (required | kCode | kLong)) == required;
}


bool
x86_ia32_selector_valid(Thread* thread, uint16 selector)
{
	const uint16 index = selector >> 3;
	if ((selector & 4) == 0) {
		if (index == 0 || index == USER_DATA_SEGMENT)
			return true;
		if (thread->arch_info.ia32_segments == 0)
			return false;
		if (index >= IA32_TLS_FIRST_SEGMENT
			&& index < IA32_TLS_FIRST_SEGMENT + IA32_TLS_SEGMENT_COUNT) {
			return thread->arch_info.ia32_tls[index - IA32_TLS_FIRST_SEGMENT]
				!= 0;
		}
		return false;
	}
	if (thread->arch_info.ia32_segments == 0)
		return false;
	uint64* ldt = atomic_pointer_get(&thread->team->arch_info.ldt);
	// an entry, once in use, is never 0 again (x86_ldt_write())
	return ldt != NULL && atomic_get64((int64*)&ldt[index]) != 0;
}


//	#pragma mark - threads


void
x86_ia32_reset_segments(Thread* thread, bool ia32)
{
	ASSERT(thread == thread_get_current_thread());
	{
		InterruptsLocker locker;
		const bool was = thread->arch_info.ia32_segments != 0;
		memset(thread->arch_info.ia32_tls, 0,
			sizeof(thread->arch_info.ia32_tls));
		thread->arch_info.ia32_fs = 0;
		thread->arch_info.ia32_gs = 0;
		thread->arch_info.ia32_segments = ia32 ? 1 : 0;
		const int cpu = smp_get_current_cpu();
		if (was || ia32)
			load_fs_gs(0, 0);
		clear_tls(cpu);
		set_ldt(cpu, NULL);
	}
	// exec: the team's other threads are gone
	x86_ldt_release(thread->team);
}


void
x86_ia32_copy_segments(Thread* child)
{
	Thread* parent = thread_get_current_thread();
	child->arch_info.ia32_segments = parent->arch_info.ia32_segments;
	memcpy(child->arch_info.ia32_tls, parent->arch_info.ia32_tls,
		sizeof(child->arch_info.ia32_tls));
	if (parent->arch_info.ia32_segments != 0) {
		x86_ia32_get_selectors(&child->arch_info.ia32_fs,
			&child->arch_info.ia32_gs);
	} else {
		child->arch_info.ia32_fs = 0;
		child->arch_info.ia32_gs = 0;
	}
}


status_t
x86_ia32_set_tls(Thread* thread, unsigned slot, uint64 descriptor)
{
	if (slot >= IA32_TLS_SEGMENT_COUNT)
		return B_BAD_INDEX;
	if (descriptor != 0) {
		if (!x86_ia32_descriptor_valid(descriptor))
			return B_BAD_VALUE;
		descriptor |= kAccessed;
	}

	InterruptsLocker locker;
	if (descriptor == 0 && thread->arch_info.ia32_tls[slot] != 0)
		descriptor = kCleared;
	thread->arch_info.ia32_tls[slot] = descriptor;
	if (thread != thread_get_current_thread()
		|| thread->arch_info.ia32_segments == 0)
		return B_OK;

	const int cpu = smp_get_current_cpu();
	x86_64_set_ia32_tls_descriptor(cpu, slot, descriptor);
	sCPUState[cpu].tls_loaded = true;
	// As Linux: FS and GS naming the entry take its new descriptor now;
	// naming a cleared one, they are null.
	uint16 fs, gs;
	x86_ia32_get_selectors(&fs, &gs);
	const uint16 selector = (IA32_TLS_FIRST_SEGMENT + slot) << 3;
	if ((fs & ~3) == selector && is_cleared(descriptor))
		fs = 0;
	if ((gs & ~3) == selector && is_cleared(descriptor))
		gs = 0;
	load_fs_gs(fs, gs);
	return B_OK;
}


uint64
x86_ia32_get_tls(Thread* thread, unsigned slot)
{
	if (slot >= IA32_TLS_SEGMENT_COUNT)
		return 0;
	uint64 descriptor = thread->arch_info.ia32_tls[slot];
	return is_cleared(descriptor) ? 0 : descriptor;
}


void
x86_ia32_get_selectors(uint16* _fs, uint16* _gs)
{
	uint16 fs, gs;
	asm volatile("movw %%fs, %w0; movw %%gs, %w1" : "=r"(fs), "=r"(gs));
	*_fs = fs;
	*_gs = gs;
}


status_t
x86_ia32_set_selectors(uint16 fs, uint16 gs)
{
	Thread* thread = thread_get_current_thread();
	if (thread->arch_info.ia32_segments == 0
		|| !x86_ia32_selector_valid(thread, fs)
		|| !x86_ia32_selector_valid(thread, gs)) {
		return B_BAD_VALUE;
	}
	InterruptsLocker locker;
	load_fs_gs(fs, gs);
	return B_OK;
}


//	#pragma mark - LDT


/*!	Runs on every CPU (call_all_cpus_sync()) when a team gets its LDT:
	a CPU running one of the team's i386 threads loads it now, so that the
	thread can use an entry the moment another one wrote it.
*/
static void
install_ldt(void* _team, int cpu)
{
	Team* team = (Team*)_team;
	Thread* thread = thread_get_current_thread();
	if (thread == NULL || thread->team != team
		|| thread->arch_info.ia32_segments == 0)
		return;
	set_ldt(cpu, team_ldt(team));
}


status_t
x86_ldt_write(Team* team, uint32 index, uint64 descriptor)
{
	if (index >= IA32_LDT_ENTRY_COUNT)
		return B_BAD_INDEX;
	if (descriptor != 0) {
		if (!x86_ia32_descriptor_valid(descriptor))
			return B_BAD_VALUE;
		descriptor |= kAccessed;
	}

	uint64* ldt = atomic_pointer_get(&team->arch_info.ldt);
	if (ldt == NULL) {
		// The LDT has room for every entry from the start: it is never
		// replaced while the team lives, so that no CPU ever has one
		// loaded that is freed (64 KiB, only for teams that use it).
		uint64* fresh = (uint64*)malloc(kLDTSize);
		if (fresh == NULL)
			return B_NO_MEMORY;
		memset(fresh, 0, kLDTSize);
		ldt = atomic_pointer_test_and_set(&team->arch_info.ldt, fresh,
			(uint64*)NULL);
		if (ldt != NULL)
			free(fresh);
		else {
			ldt = fresh;
			call_all_cpus_sync(install_ldt, team);
		}
	}

	int64* entry = (int64*)&ldt[index];
	if (descriptor != 0)
		atomic_set64(entry, (int64)descriptor);
	else {
		// an entry in use becomes kCleared, never 0 (see ia32_segments.h)
		int64 old;
		do {
			old = atomic_get64(entry);
			if (old == 0 || (uint64)old == kCleared)
				break;
		} while (atomic_test_and_set64(entry, (int64)kCleared, old) != old);
	}

	int32 count;
	while ((count = atomic_get(&team->arch_info.ldt_entries))
			< (int32)index + 1) {
		if (atomic_test_and_set(&team->arch_info.ldt_entries,
				(int32)index + 1, count) == count)
			break;
	}
	return B_OK;
}


int32
x86_ldt_read(Team* team, uint64* buffer, uint32 count)
{
	uint64* ldt = atomic_pointer_get(&team->arch_info.ldt);
	if (ldt == NULL)
		return 0;
	int32 entries = atomic_get(&team->arch_info.ldt_entries);
	for (uint32 i = 0; i < count && i < (uint32)entries; i++) {
		uint64 descriptor = (uint64)atomic_get64((int64*)&ldt[i]);
		buffer[i] = is_cleared(descriptor) ? 0 : descriptor;
	}
	return entries;
}


status_t
x86_ldt_fork(Team* parent, Team* child)
{
	child->arch_info.ldt = NULL;
	child->arch_info.ldt_entries = 0;
	uint64* ldt = atomic_pointer_get(&parent->arch_info.ldt);
	if (ldt == NULL)
		return B_OK;
	uint64* copy = (uint64*)malloc(kLDTSize);
	if (copy == NULL)
		return B_NO_MEMORY;
	for (uint32 i = 0; i < IA32_LDT_ENTRY_COUNT; i++)
		copy[i] = (uint64)atomic_get64((int64*)&ldt[i]);
	child->arch_info.ldt_entries = atomic_get(&parent->arch_info.ldt_entries);
	atomic_pointer_set(&child->arch_info.ldt, copy);
	return B_OK;
}


void
x86_ldt_release(Team* team)
{
	uint64* ldt = atomic_pointer_get_and_set(&team->arch_info.ldt,
		(uint64*)NULL);
	atomic_set(&team->arch_info.ldt_entries, 0);
	if (ldt == NULL)
		return;
	// No thread of the team runs its user code: every CPU that ran one
	// switched away from it since, loading another LDT or none, except
	// this one in exec (or a dying thread's own CPU).
	{
		InterruptsLocker locker;
		const int cpu = smp_get_current_cpu();
		if (sCPUState[cpu].ldt == ldt)
			set_ldt(cpu, NULL);
	}
	free(ldt);
}


//	#pragma mark - context switch


/*!	Before the switch's FS/GS base writes (x86_set_tls_context()): saves
	\a from's selectors, and loads \a to's TLS entries and LDT, or, for a
	thread without i386 segments, null selectors (before the base writes,
	since loading a null selector may clear the base) and empty entries.
	Called only when \a from or \a to has i386 segments, with interrupts
	disabled.
*/
void
x86_ia32_context_switch_out(Thread* from, Thread* to)
{
	const int cpu = to->cpu->cpu_num;
	if (from->arch_info.ia32_segments != 0) {
		x86_ia32_get_selectors(&from->arch_info.ia32_fs,
			&from->arch_info.ia32_gs);
	}
	if (to->arch_info.ia32_segments != 0) {
		load_tls(cpu, to);
		set_ldt(cpu, team_ldt(to->team));
		return;
	}
	if (from->arch_info.ia32_segments != 0)
		load_fs_gs(0, 0);
	clear_tls(cpu);
	set_ldt(cpu, NULL);
}


/*!	After the base writes: \a to's FS and GS, each checked first (null if
	the entry it names is not in use; it always is, see ia32_segments.h).
*/
void
x86_ia32_context_switch_in(Thread* to)
{
	uint16 fs = to->arch_info.ia32_fs;
	uint16 gs = to->arch_info.ia32_gs;
	if (!x86_ia32_selector_valid(to, fs))
		fs = 0;
	if (!x86_ia32_selector_valid(to, gs))
		gs = 0;
	load_fs_gs(fs, gs);
}

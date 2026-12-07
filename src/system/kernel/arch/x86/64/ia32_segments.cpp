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
#include <lock.h>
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
// fault in ring 0; any access through it faults in user mode. A program can
// write the same descriptor (any descriptor it can write, the useable (AVL)
// bit included), so which entries were cleared is kept beside them: the
// thread's ia32_tls_cleared bits, and a bitmap after the LDT's entries
// (review of #133).
static const uint64 kCleared = kAccessed | kWritable | kCodeOrData | kDPLMask
	| kPresent | kDefault32;

// the LDT the CPU sees (LDTR's limit), then the bitmap of its cleared
// entries
static const size_t kLDTSize = IA32_LDT_ENTRY_COUNT * sizeof(uint64);
static const size_t kLDTAllocationSize = kLDTSize + IA32_LDT_ENTRY_COUNT / 8;

// Serializes the changes of every team's LDT, its creation included
// (review of #133): a new LDT is installed on every CPU before any
// x86_ldt_write() returns or writes an entry of it. Reads take it too, so
// that an entry and its cleared bit are seen together. modify_ldt() is
// rare (a team's first TLS segment, Wine's thread setup).
static mutex sLDTLock = MUTEX_INITIALIZER("ia32 LDT");

struct cpu_ia32_state {
	bool			tls_loaded;		// the GDT TLS entries are not null
	const uint64*	ldt;			// the LDT loaded
} _ALIGNED(16);

static cpu_ia32_state sCPUState[SMP_MAX_CPUS];


static inline uint8*
ldt_cleared_bits(uint64* ldt)
{
	return (uint8*)(ldt + IA32_LDT_ENTRY_COUNT);
}


static inline bool
ldt_entry_cleared(uint64* ldt, uint32 index)
{
	return (ldt_cleared_bits(ldt)[index / 8] & (1 << (index % 8))) != 0;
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


//!	As load_fs_gs(), DS and ES first (they do not change any base).
static inline void
load_selectors(const ia32_selectors& selectors)
{
	asm volatile("movw %w0, %%ds; movw %w1, %%es"
		: : "r"(selectors.ds), "r"(selectors.es) : "memory");
	load_fs_gs(selectors.fs, selectors.gs);
}


static inline void
load_user_data_ds_es()
{
	asm volatile("movw %w0, %%ds; movw %w0, %%es"
		: : "r"((uint16)USER_DATA_SELECTOR) : "memory");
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


/*!	Interrupts disabled, before every selector check and load in ring 0
	(review of #133): the CPU has the LDT of \a thread's team, so that a
	check that finds an LDT entry in use and the load agree, whatever
	another CPU did to the team's LDT meanwhile.
*/
static inline void
sync_ldt(int cpu, Thread* thread)
{
	set_ldt(cpu, team_ldt(thread->team));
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


static inline bool
selectors_valid(Thread* thread, const ia32_selectors& selectors)
{
	return x86_ia32_selector_valid(thread, selectors.ds)
		&& x86_ia32_selector_valid(thread, selectors.es)
		&& x86_ia32_selector_valid(thread, selectors.fs)
		&& x86_ia32_selector_valid(thread, selectors.gs);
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
		thread->arch_info.ia32_tls_cleared = 0;
		thread->arch_info.ia32_ds = USER_DATA_SELECTOR;
		thread->arch_info.ia32_es = USER_DATA_SELECTOR;
		thread->arch_info.ia32_fs = 0;
		thread->arch_info.ia32_gs = 0;
		thread->arch_info.ia32_segments = ia32 ? 1 : 0;
		const int cpu = smp_get_current_cpu();
		if (was || ia32) {
			load_user_data_ds_es();
			load_fs_gs(0, 0);
		}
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
	child->arch_info.ia32_tls_cleared = parent->arch_info.ia32_tls_cleared;
	if (parent->arch_info.ia32_segments != 0) {
		ia32_selectors selectors;
		x86_ia32_get_selectors(&selectors);
		child->arch_info.ia32_ds = selectors.ds;
		child->arch_info.ia32_es = selectors.es;
		child->arch_info.ia32_fs = selectors.fs;
		child->arch_info.ia32_gs = selectors.gs;
	} else {
		child->arch_info.ia32_ds = USER_DATA_SELECTOR;
		child->arch_info.ia32_es = USER_DATA_SELECTOR;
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
	const uint8 bit = 1 << slot;
	bool cleared = false;
	if (descriptor != 0)
		thread->arch_info.ia32_tls_cleared &= ~bit;
	else if (thread->arch_info.ia32_tls[slot] != 0) {
		descriptor = kCleared;
		thread->arch_info.ia32_tls_cleared |= bit;
		cleared = true;
	}
	thread->arch_info.ia32_tls[slot] = descriptor;
	if (thread != thread_get_current_thread()
		|| thread->arch_info.ia32_segments == 0)
		return B_OK;

	const int cpu = smp_get_current_cpu();
	x86_64_set_ia32_tls_descriptor(cpu, slot, descriptor);
	sCPUState[cpu].tls_loaded = true;
	// As Linux's do_set_thread_area(): DS, ES, FS and GS naming the entry
	// take its new descriptor now; naming a cleared one, they are null.
	// The others are loaded again as they are (all checked when loaded).
	ia32_selectors selectors;
	x86_ia32_get_selectors(&selectors);
	if (cleared) {
		const uint16 selector = (IA32_TLS_FIRST_SEGMENT + slot) << 3;
		uint16* loaded[4] = { &selectors.ds, &selectors.es, &selectors.fs,
			&selectors.gs };
		for (int i = 0; i < 4; i++) {
			if ((*loaded[i] & ~3) == selector)
				*loaded[i] = 0;
		}
	}
	sync_ldt(cpu, thread);
	load_selectors(selectors);
	return B_OK;
}


uint64
x86_ia32_get_tls(Thread* thread, unsigned slot)
{
	if (slot >= IA32_TLS_SEGMENT_COUNT)
		return 0;
	if ((thread->arch_info.ia32_tls_cleared & (1 << slot)) != 0)
		return 0;
	return thread->arch_info.ia32_tls[slot];
}


void
x86_ia32_get_selectors(ia32_selectors* _selectors)
{
	uint16 ds, es, fs, gs;
	asm volatile("movw %%ds, %w0; movw %%es, %w1; movw %%fs, %w2; "
		"movw %%gs, %w3" : "=r"(ds), "=r"(es), "=r"(fs), "=r"(gs));
	_selectors->ds = ds;
	_selectors->es = es;
	_selectors->fs = fs;
	_selectors->gs = gs;
}


status_t
x86_ia32_set_selectors(const ia32_selectors& selectors)
{
	Thread* thread = thread_get_current_thread();
	if (thread->arch_info.ia32_segments == 0)
		return B_BAD_VALUE;
	// review of #133: checked and loaded with interrupts disabled and the
	// team's LDT on this CPU, so that an LDT entry found in use is loadable
	InterruptsLocker locker;
	sync_ldt(smp_get_current_cpu(), thread);
	if (!selectors_valid(thread, selectors))
		return B_BAD_VALUE;
	load_selectors(selectors);
	return B_OK;
}


//	#pragma mark - LDT


/*!	Runs on every CPU (call_all_cpus_sync()) when a team gets its LDT:
	a CPU running one of the team's i386 threads loads it now, so that the
	thread can use an entry the moment another one wrote it. A CPU that
	switches to one later loads it then (the LDT is published first).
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

	// Review of #133: one change at a time, and a new LDT is installed on
	// every CPU before anyone (its creator or another thread of the team)
	// writes an entry of it and returns. Before, the thread that lost the
	// race to create it returned at once, and an entry it wrote could be
	// loaded (in ring 0, by rt_sigreturn) on a CPU that did not have the
	// LDT yet: a #GP between the two SWAPGS.
	MutexLocker locker(sLDTLock);
	uint64* ldt = team->arch_info.ldt;
	if (ldt == NULL) {
		// The LDT has room for every entry from the start: it is never
		// replaced while the team lives, so that no CPU ever has one
		// loaded that is freed (64 KiB, only for teams that use it).
		ldt = (uint64*)malloc(kLDTAllocationSize);
		if (ldt == NULL)
			return B_NO_MEMORY;
		memset(ldt, 0, kLDTAllocationSize);
		// published first: a CPU switching to one of the team's threads
		// from now on loads it, every other one gets the call
		atomic_pointer_set(&team->arch_info.ldt, ldt);
		call_all_cpus_sync(install_ldt, team);
	}

	// An entry in use becomes kCleared, never 0 again (see
	// ia32_segments.h); x86_ia32_selector_valid() reads the entries
	// without the lock, and only tests them for 0.
	int64* entry = (int64*)&ldt[index];
	uint8& clearedBits = ldt_cleared_bits(ldt)[index / 8];
	const uint8 bit = 1 << (index % 8);
	if (descriptor != 0) {
		atomic_set64(entry, (int64)descriptor);
		clearedBits &= ~bit;
	} else if (atomic_get64(entry) != 0) {
		atomic_set64(entry, (int64)kCleared);
		clearedBits |= bit;
	}

	if (team->arch_info.ldt_entries < (int32)index + 1)
		atomic_set(&team->arch_info.ldt_entries, (int32)index + 1);
	return B_OK;
}


int32
x86_ldt_read(Team* team, uint64* buffer, uint32 count)
{
	MutexLocker locker(sLDTLock);
	uint64* ldt = team->arch_info.ldt;
	if (ldt == NULL)
		return 0;
	int32 entries = team->arch_info.ldt_entries;
	for (uint32 i = 0; i < count && i < (uint32)entries; i++)
		buffer[i] = ldt_entry_cleared(ldt, i) ? 0 : ldt[i];
	return entries;
}


status_t
x86_ldt_fork(Team* parent, Team* child)
{
	child->arch_info.ldt = NULL;
	child->arch_info.ldt_entries = 0;
	MutexLocker locker(sLDTLock);
	uint64* ldt = parent->arch_info.ldt;
	if (ldt == NULL)
		return B_OK;
	uint64* copy = (uint64*)malloc(kLDTAllocationSize);
	if (copy == NULL)
		return B_NO_MEMORY;
	memcpy(copy, ldt, kLDTAllocationSize);
	child->arch_info.ldt_entries = parent->arch_info.ldt_entries;
	// the child has not run yet: a CPU loads its LDT when it switches to it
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
		ia32_selectors selectors;
		x86_ia32_get_selectors(&selectors);
		from->arch_info.ia32_ds = selectors.ds;
		from->arch_info.ia32_es = selectors.es;
		from->arch_info.ia32_fs = selectors.fs;
		from->arch_info.ia32_gs = selectors.gs;
	}
	if (to->arch_info.ia32_segments != 0) {
		load_tls(cpu, to);
		set_ldt(cpu, team_ldt(to->team));
		return;
	}
	if (from->arch_info.ia32_segments != 0) {
		// no descriptor of the i386 thread's stays cached in a segment
		// register of the next one (review of #133)
		load_user_data_ds_es();
		load_fs_gs(0, 0);
	}
	clear_tls(cpu);
	set_ldt(cpu, NULL);
}


/*!	After the base writes: \a to's DS, ES, FS and GS, each checked first
	(if the entry one names is not in use, which cannot happen (see
	ia32_segments.h): the user data segment for DS and ES, null for FS and
	GS). Its team's LDT is loaded again first: another CPU may have
	created it since x86_ia32_context_switch_out() (review of #133).
*/
void
x86_ia32_context_switch_in(Thread* to)
{
	sync_ldt(to->cpu->cpu_num, to);
	ia32_selectors selectors = { to->arch_info.ia32_ds, to->arch_info.ia32_es,
		to->arch_info.ia32_fs, to->arch_info.ia32_gs };
	if (!x86_ia32_selector_valid(to, selectors.ds))
		selectors.ds = USER_DATA_SELECTOR;
	if (!x86_ia32_selector_valid(to, selectors.es))
		selectors.es = USER_DATA_SELECTOR;
	if (!x86_ia32_selector_valid(to, selectors.fs))
		selectors.fs = 0;
	if (!x86_ia32_selector_valid(to, selectors.gs))
		selectors.gs = 0;
	load_selectors(selectors);
}

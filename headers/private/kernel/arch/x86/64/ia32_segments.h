/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _KERNEL_ARCH_X86_64_IA32_SEGMENTS_H
#define _KERNEL_ARCH_X86_64_IA32_SEGMENTS_H


/*!	Renga (batch 18, roadmap R13b PR 4): the 32-bit segments of a foreign
	ABI's i386 threads (Renguin's i386 Linux programs): three GDT TLS
	entries per thread (Linux's set_thread_area()), an LDT per team
	(modify_ldt()) and the FS and GS selectors that name them.

	Only threads marked with x86_ia32_reset_segments() have them; the
	context switch does nothing new for any other thread. A descriptor is
	accepted only if it is a present, 32-bit, writable data segment of
	DPL 3 (x86_ia32_descriptor_valid()), so that none can be a call gate,
	a system or 64-bit descriptor, code, or a 16-bit stack segment. An entry
	that held one is never made unloadable again: clearing it installs a
	writable data segment of one byte at address 0 instead (reported as
	empty; which entries were cleared is kept beside them, so that no
	descriptor a program writes reads back as empty). So a selector the
	program loaded, in SS too, stays loadable until the entry's team or
	thread is gone, and the kernel's IRET and selector loads cannot fault
	on it in ring 0. Every load of DS, ES, FS or GS in ring 0 checks the
	selector and has the thread's team's LDT on the CPU first, with
	interrupts disabled; modify_ldt() returns only once a new LDT is on
	every CPU running the team (review of #133).
	docs/design/renguin-security-model.md section 7 has the design.
*/


#include <SupportDefs.h>
#include <arch/x86/descriptors.h>


namespace BKernel {
	struct Thread;
	struct Team;
}
using BKernel::Thread;
using BKernel::Team;


//! The data segment selectors of an i386 thread
struct ia32_selectors {
	uint16	ds;
	uint16	es;
	uint16	fs;
	uint16	gs;
};


bool		x86_ia32_descriptor_valid(uint64 descriptor);
bool		x86_ia32_selector_valid(Thread* thread, uint16 selector);
				// null, the user data segment, one of the thread's GDT TLS
				// entries that is in use, or an entry of its team's LDT that
				// is in use

void		x86_ia32_reset_segments(Thread* thread, bool ia32);
				// the current thread, the only one of its team (exec): no
				// TLS entries, no LDT, null FS and GS, the user data segment
				// in DS and ES; i386 segments from now on if \a ia32
void		x86_ia32_copy_segments(Thread* child);
				// a new thread of the current thread's team (clone), or the
				// thread of a fork child: its segments, TLS entries and DS,
				// ES, FS and GS selectors

status_t	x86_ia32_set_tls(Thread* thread, unsigned slot,
				uint64 descriptor);
				// the current thread, or one that has not run yet; 0 clears
				// the entry. B_BAD_VALUE for an invalid descriptor.
uint64		x86_ia32_get_tls(Thread* thread, unsigned slot);
				// 0 for an entry not in use
void		x86_ia32_get_selectors(ia32_selectors* _selectors);
status_t	x86_ia32_set_selectors(const ia32_selectors& selectors);
				// the current thread's; B_BAD_VALUE unless all four are
				// valid (then none is loaded)

status_t	x86_ldt_write(Team* team, uint32 index, uint64 descriptor);
				// 0 clears the entry. B_BAD_INDEX, B_BAD_VALUE, B_NO_MEMORY.
int32		x86_ldt_read(Team* team, uint64* buffer, uint32 count);
				// copies up to \a count entries; returns the team's number
				// of entries (the highest written + 1; 0: no LDT)
status_t	x86_ldt_fork(Team* parent, Team* child);
void		x86_ldt_release(Team* team);
				// the team has no thread running its user code any more

void		x86_ia32_context_switch_out(Thread* from, Thread* to);
void		x86_ia32_context_switch_in(Thread* to);


#endif	/* _KERNEL_ARCH_X86_64_IA32_SEGMENTS_H */

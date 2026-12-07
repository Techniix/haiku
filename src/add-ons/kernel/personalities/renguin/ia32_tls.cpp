/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * The conversion between Linux's struct user_desc and a segment
 * descriptor (user_desc_to_descriptor(), descriptor_to_user_desc()) follows
 * FreeBSD's LINUX_LDT_entry_a/b and LINUX_GET_* macros in
 * sys/amd64/linux32/linux.h at b50c2ed425e85abfc652f7c5b7d6e2f8537727a1:
 *
 *   SPDX-License-Identifier: BSD-3-Clause
 *   Copyright (c) 2004 Tim J. Robbins
 *   Copyright (c) 2001 Doug Rabson
 *   Copyright (c) 1994-1996 Søren Schmidt
 *   All rights reserved.
 *
 *   Redistribution and use in source and binary forms, with or without
 *   modification, are permitted provided that the following conditions
 *   are met:
 *   1. Redistributions of source code must retain the above copyright
 *      notice, this list of conditions and the following disclaimer
 *      in this position and unchanged.
 *   2. Redistributions in binary form must reproduce the above copyright
 *      notice, this list of conditions and the following disclaimer in the
 *      documentation and/or other materials provided with the distribution.
 *   3. The name of the author may not be used to endorse or promote products
 *      derived from this software without specific prior written permission
 *
 *   THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 *   IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 *   OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 *   IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 *   INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 *   NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 *   DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 *   THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 *   (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 *   THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * The rest is Renguin's (MIT).
 */


/*!	R13b PR 4: thread areas and the LDT of i386 programs.
	- set_thread_area (243), get_thread_area (244): the thread's three GDT
	  TLS entries, 12-14 as on x86-64 Linux (entry -1 takes the first free
	  one);
	- clone's CLONE_SETTLS of an i386 thread: a struct user_desc* for the
	  new thread's entry;
	- modify_ldt (123): functions 0 (read), 1 and 0x11 (write), 2 (read the
	  default LDT).
	The kernel keeps them (src/system/kernel/arch/x86/64/ia32_segments.cpp)
	and takes only present, 32-bit, writable data segments of DPL 3; here
	every other request is EINVAL, as are 16-bit, code, read-only and
	not-present segments, which Linux takes (security model section 7).
*/


#include "renguin.h"
#include "linux_defs.h"

#include <stdlib.h>
#include <string.h>

#include <AutoDeleter.h>
#include <arch/x86/64/ia32_segments.h>
#include <thread.h>


struct i386_user_desc {
	int32	entry_number;
	uint32	base_addr;
	uint32	limit;
	uint32	flags;
		// seg_32bit:1, contents:2, read_exec_only:1, limit_in_pages:1,
		// seg_not_present:1, useable:1, lm:1 (64-bit kernels only)
};

static_assert(sizeof(i386_user_desc) == 16, "struct user_desc of i386");

#define UD_SEG_32BIT(u)			((u).flags & 1)
#define UD_CONTENTS(u)			(((u).flags >> 1) & 3)
#define UD_READ_EXEC_ONLY(u)	(((u).flags >> 3) & 1)
#define UD_LIMIT_IN_PAGES(u)	(((u).flags >> 4) & 1)
#define UD_SEG_NOT_PRESENT(u)	(((u).flags >> 5) & 1)
#define UD_USEABLE(u)			(((u).flags >> 6) & 1)
#define UD_LM(u)				(((u).flags >> 7) & 1)

static const int kTLSFirst = IA32_TLS_FIRST_SEGMENT;
static const int kTLSLast = IA32_TLS_FIRST_SEGMENT + IA32_TLS_SEGMENT_COUNT
	- 1;


//! Linux's LDT_empty() (x86-64: lm too): the descriptor that clears
static bool
user_desc_empty(const i386_user_desc& u)
{
	return u.base_addr == 0 && u.limit == 0 && UD_CONTENTS(u) == 0
		&& UD_READ_EXEC_ONLY(u) == 1 && UD_SEG_32BIT(u) == 0
		&& UD_LIMIT_IN_PAGES(u) == 0 && UD_SEG_NOT_PRESENT(u) == 1
		&& UD_USEABLE(u) == 0 && UD_LM(u) == 0;
}


//! Linux's LDT_zero(): all fields 0, which clears too
static bool
user_desc_zero(const i386_user_desc& u)
{
	return u.base_addr == 0 && u.limit == 0 && (u.flags & 0x7f) == 0;
}


//! What Renguin takes: a present, 32-bit, writable data segment
static bool
user_desc_allowed(const i386_user_desc& u)
{
	return UD_SEG_32BIT(u) == 1 && UD_CONTENTS(u) <= 1
		&& UD_READ_EXEC_ONLY(u) == 0 && UD_SEG_NOT_PRESENT(u) == 0
		&& UD_LM(u) == 0;
}


//! FreeBSD's LINUX_LDT_entry_a/b: S = 1 and DPL 3 (the 0x7000) always
static uint64
user_desc_to_descriptor(const i386_user_desc& u)
{
	uint32 low = ((u.base_addr & 0xffff) << 16) | (u.limit & 0xffff);
	uint32 high = (u.base_addr & 0xff000000)
		| (u.limit & 0xf0000)
		| (UD_CONTENTS(u) << 10)
		| ((UD_SEG_NOT_PRESENT(u) == 0) << 15)
		| ((u.base_addr & 0x00ff0000) >> 16)
		| ((UD_READ_EXEC_ONLY(u) == 0) << 9)
		| (UD_SEG_32BIT(u) << 22)
		| (UD_USEABLE(u) << 20)
		| (UD_LIMIT_IN_PAGES(u) << 23)
		| 0x7000;
	return (uint64)high << 32 | low;
}


//! FreeBSD's LINUX_GET_* (Linux's fill_user_desc()); 0 reads as empty
static void
descriptor_to_user_desc(uint64 descriptor, int32 entry, i386_user_desc* u)
{
	uint32 low = (uint32)descriptor;
	uint32 high = (uint32)(descriptor >> 32);
	u->entry_number = entry;
	u->base_addr = (low >> 16) | ((high & 0xff) << 16) | (high & 0xff000000);
	u->limit = (low & 0xffff) | (high & 0xf0000);
	u->flags = ((high >> 22) & 1)
		| (((high >> 10) & 3) << 1)
		| ((((high >> 9) & 1) ^ 1) << 3)
		| (((high >> 23) & 1) << 4)
		| ((((high >> 15) & 1) ^ 1) << 5)
		| (((high >> 20) & 1) << 6)
		| (((high >> 21) & 1) << 7);
}


/*!	The descriptor for a thread area (0: clear), or EINVAL; Linux's
	tls_desc_okay() rules plus Renguin's (no read-only segment).
*/
static int64
thread_area_descriptor(const i386_user_desc& u, uint64* _descriptor)
{
	if (user_desc_empty(u) || user_desc_zero(u)) {
		*_descriptor = 0;
		return 0;
	}
	if (!user_desc_allowed(u))
		return -LX_EINVAL;
	*_descriptor = user_desc_to_descriptor(u);
	return 0;
}


int64
renguin_i386_set_thread_area(uint64 address)
{
	Thread* thread = thread_get_current_thread();
	i386_user_desc u;
	if (renguin_copy_in(&u, address, sizeof(u)) != B_OK)
		return -LX_EFAULT;
	int32 index = u.entry_number;
	if (index == -1) {
		// the first free entry, written back before anything is checked,
		// as Linux
		for (int i = kTLSFirst; i <= kTLSLast && index == -1; i++) {
			if (x86_ia32_get_tls(thread, i - kTLSFirst) == 0)
				index = i;
		}
		if (index == -1)
			return -LX_ESRCH;
		if (renguin_copy_out(address + offsetof(i386_user_desc, entry_number),
				&index, sizeof(index)) != B_OK) {
			return -LX_EFAULT;
		}
	}
	if (index < kTLSFirst || index > kTLSLast)
		return -LX_EINVAL;
	uint64 descriptor;
	int64 status = thread_area_descriptor(u, &descriptor);
	if (status != 0)
		return status;
	return x86_ia32_set_tls(thread, index - kTLSFirst, descriptor) == B_OK
		? 0 : -LX_EINVAL;
}


int64
renguin_i386_get_thread_area(uint64 address)
{
	int32 index;
	if (renguin_copy_in(&index, address, sizeof(index)) != B_OK)
		return -LX_EFAULT;
	if (index < kTLSFirst || index > kTLSLast)
		return -LX_EINVAL;
	i386_user_desc u;
	descriptor_to_user_desc(
		x86_ia32_get_tls(thread_get_current_thread(), index - kTLSFirst),
		index, &u);
	return renguin_copy_out(address, &u, sizeof(u)) == B_OK ? 0 : -LX_EFAULT;
}


/*!	R13b PR 5: PTRACE_GET_THREAD_AREA: entry \a index of the stopped
	tracee \a thread, as its own get_thread_area() would give it, into
	\a _desc (the 16-byte struct user_desc). The tracee's entries change
	only by its own calls, which it cannot make while it is stopped.
*/
int64
renguin_i386_thread_area_of(Thread* thread, int32 index, void* _desc)
{
	if (index < kTLSFirst || index > kTLSLast)
		return -LX_EINVAL;
	i386_user_desc u;
	descriptor_to_user_desc(x86_ia32_get_tls(thread, index - kTLSFirst),
		index, &u);
	memcpy(_desc, &u, sizeof(u));
	return 0;
}


/*!	clone(CLONE_SETTLS) of an i386 thread: the user_desc at \a address
	names one of the new thread's entries (no -1, as Linux).
*/
int64
renguin_i386_clone_tls(uint64 address, unsigned* _slot, uint64* _descriptor)
{
	i386_user_desc u;
	if (renguin_copy_in(&u, address, sizeof(u)) != B_OK)
		return -LX_EFAULT;
	if (u.entry_number < kTLSFirst || u.entry_number > kTLSLast)
		return -LX_EINVAL;
	*_slot = u.entry_number - kTLSFirst;
	return thread_area_descriptor(u, _descriptor);
}


static int64
zero_out(uint64 address, size_t size)
{
	static const uint8 kZero[256] = {};
	for (size_t done = 0; done < size; done += sizeof(kZero)) {
		size_t chunk = min_c(size - done, sizeof(kZero));
		if (renguin_copy_out(address + done, kZero, chunk) != B_OK)
			return -LX_EFAULT;
	}
	return 0;
}


static int64
read_ldt(uint64 address, uint64 byteCount)
{
	const size_t maxSize = IA32_LDT_ENTRY_COUNT * sizeof(uint64);
	size_t size = min_c((size_t)byteCount, maxSize);
	Team* team = thread_get_current_thread()->team;
	if (x86_ldt_read(team, NULL, 0) == 0)
		return 0;
	uint32 count = (uint32)((size + sizeof(uint64) - 1) / sizeof(uint64));
	uint64* entries = (uint64*)malloc(count * sizeof(uint64));
	MemoryDeleter deleter(entries);
	if (entries == NULL)
		return -LX_ENOMEM;
	int32 total = x86_ldt_read(team, entries, count);
	size_t have = min_c((size_t)total * sizeof(uint64), size);
	if (renguin_copy_out(address, entries, have) != B_OK)
		return -LX_EFAULT;
	// as Linux: the rest zero-filled, the whole count read
	if (have < size && zero_out(address + have, size - have) != 0)
		return -LX_EFAULT;
	return (int64)size;
}


static int64
write_ldt(uint64 address, uint64 byteCount, bool oldMode)
{
	i386_user_desc u;
	if (byteCount != sizeof(u))
		return -LX_EINVAL;
	if (renguin_copy_in(&u, address, sizeof(u)) != B_OK)
		return -LX_EFAULT;
	if ((uint32)u.entry_number >= IA32_LDT_ENTRY_COUNT)
		return -LX_EINVAL;
	if (UD_CONTENTS(u) == 3 && (oldMode || UD_SEG_NOT_PRESENT(u) == 0))
		return -LX_EINVAL;

	uint64 descriptor = 0;
	if (u.base_addr == 0 && u.limit == 0 && (oldMode || user_desc_empty(u))) {
		// clears the entry
	} else {
		if (!user_desc_allowed(u))
			return -LX_EINVAL;
		if (oldMode)
			u.flags &= ~(1u << 6);		// useable
		descriptor = user_desc_to_descriptor(u);
	}
	switch (x86_ldt_write(thread_get_current_thread()->team,
			(uint32)u.entry_number, descriptor)) {
		case B_OK:
			return 0;
		case B_NO_MEMORY:
			return -LX_ENOMEM;
		default:
			return -LX_EINVAL;
	}
}


int64
renguin_i386_modify_ldt(uint64 function, uint64 address, uint64 byteCount)
{
	switch ((int32)function) {
		case 0:
			return read_ldt(address, byteCount);
		case 1:
			return write_ldt(address, byteCount, true);
		case 0x11:
			return write_ldt(address, byteCount, false);
		case 2:
		{
			// the default LDT: 128 zero bytes on x86-64 Linux
			size_t size = min_c((size_t)byteCount, (size_t)128);
			if (zero_out(address, size) != 0)
				return -LX_EFAULT;
			return (int64)size;
		}
	}
	return -LX_ENOSYS;
}

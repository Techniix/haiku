/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * The i386 tracee of libc-ptrace-i386 (batch 18, roadmap R13b PR 5),
 * without libc: it takes GDT TLS entry 12 for a block of its own, loads
 * %gs with it (0x63) and makes one getpid() with known values in five
 * argument registers:
 *
 *   ebx 0x11111111, ecx the block's address, edx 0x63 (the selector),
 *   esi 0x44444444, edi 0x55555555
 *
 * Its tracer reads them at the syscall-enter-stop, sets %fs to 0x63 and
 * %gs to 0 there, and the call's result to 0x12345 at the syscall-exit-
 * stop. Then this program checks what it got back and prints "tracee"
 * (or "tracee: FAIL <step>"); exit status 0 when everything held.
 * Run on its own (no tracer) it prints "untraced" and exits with 0.
 */

#include "sys32.h"

#define NR_set_thread_area	243

#define UD_SEG_32BIT		0x01
#define UD_LIMIT_IN_PAGES	0x10

struct user_desc {
	int		entry_number;
	u32		base_addr;
	u32		limit;
	u32		flags;
};

static volatile u32 sBlock[4] = { 0x0b10c0de, 0, 0, 0 };


static u16
get_fs(void)
{
	u16 value;
	__asm__ volatile("movw %%fs, %0" : "=r"(value));
	return value;
}


static u16
get_gs(void)
{
	u16 value;
	__asm__ volatile("movw %%gs, %0" : "=r"(value));
	return value;
}


void
start(unsigned long* stack)
{
	(void)stack;
	struct user_desc desc;
	desc.entry_number = -1;
	desc.base_addr = (u32)sBlock;
	desc.limit = 0xfffff;
	desc.flags = UD_SEG_32BIT | UD_LIMIT_IN_PAGES;
	if (call1(NR_set_thread_area, &desc) != 0 || desc.entry_number != 12) {
		check("tracee", 1);
		quit(1);
	}
	u16 selector = (u16)(desc.entry_number << 3 | 3);
	__asm__ volatile("movw %0, %%gs" : : "r"(selector) : "memory");

	long pid = call5(NR_getpid, 0x11111111, sBlock, selector, 0x44444444,
		0x55555555);
	u16 fs = get_fs();
	u16 gs = get_gs();
	if (pid == 0x12345 && fs == 0x63 && gs == 0) {
		check("tracee", 0);
		quit(0);
	}
	if (pid != 0x12345 && fs == 0 && gs == 0x63) {
		say("untraced");
		quit(0);
	}
	check("tracee", pid != 0x12345 ? 2 : fs != 0x63 ? 3 : 4);
	quit(1);
}

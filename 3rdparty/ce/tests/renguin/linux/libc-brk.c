/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * The program break through the raw brk system call under Renguin (static
 * glibc program; batch 20, found through LTP brk01). One line per part that
 * worked, then "ok"; on a failure the lines of /proc/self/maps follow.
 *
 *  steps   brk(cur + 2 pages - 1), brk(cur), brk(cur - (2 pages - 1)), 11
 *          times, as brk01 does: each answer is the address asked for, and
 *          the new memory can be written
 *  fork    a forked child whose parent had grown the break (the child's
 *          heap is a copy) does the same, starting where the parent's
 *          break was
 *  overlay musl's malloc maps a PROT_NONE page with MAP_FIXED over the top
 *          of the heap it grew with brk(): the break stays where it was,
 *          grows and shrinks from there, in the process and in a forked
 *          child (Renguin's heap area was cut in two, and the child's
 *          break went back to the end of the first piece)
 */

#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>


static void
dump_maps(void)
{
	FILE* maps = fopen("/proc/self/maps", "r");
	if (maps == NULL)
		return;
	char line[256];
	while (fgets(line, sizeof(line), maps) != NULL)
		printf("maps: %s", line);
	fclose(maps);
}


#define CHECK(condition, ...) \
	do { \
		if (!(condition)) { \
			printf("FAIL %s:%d: ", __func__, __LINE__); \
			printf(__VA_ARGS__); \
			printf(" (errno %d %s)\n", errno, strerror(errno)); \
			dump_maps(); \
			exit(1); \
		} \
	} while (0)


static uintptr_t
raw_brk(uintptr_t address)
{
	return (uintptr_t)syscall(SYS_brk, address);
}


static void
steps(const char* name)
{
	const uintptr_t increment = (uintptr_t)getpagesize() * 2 - 1;
	uintptr_t current = raw_brk(0);
	for (int i = 0; i < 33; i++) {
		uintptr_t wanted = i % 3 == 0 ? current + increment
			: i % 3 == 1 ? current : current - increment;
		uintptr_t got = raw_brk(wanted);
		CHECK(got == wanted, "%s step %d: brk(%#lx) answered %#lx (was %#lx)",
			name, i, (unsigned long)wanted, (unsigned long)got,
			(unsigned long)current);
		current = got;
		if (i % 3 == 0)
			*(volatile char*)current = 0;
	}
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	steps("parent");
	printf("steps\n");

	// grow the parent's break by a few pages, then fork
	uintptr_t base = raw_brk(0);
	CHECK(raw_brk(base + 5 * 4096 + 100) == base + 5 * 4096 + 100,
		"growing the parent's break");
	pid_t child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		uintptr_t inherited = raw_brk(0);
		CHECK(inherited == base + 5 * 4096 + 100,
			"the child's break %#lx, the parent's %#lx",
			(unsigned long)inherited, (unsigned long)(base + 5 * 4096 + 100));
		steps("child");
		_exit(0);
	}
	int status;
	CHECK(waitpid(child, &status, 0) == child, "waitpid");
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"the child failed (status %#x)", status);
	printf("fork\n");

	// overlay: two pages above a page boundary, the top one mapped over
	uintptr_t page = (uintptr_t)getpagesize();
	uintptr_t bottom = (raw_brk(0) + page - 1) & ~(page - 1);
	CHECK(raw_brk(bottom + 2 * page) == bottom + 2 * page,
		"growing the break by two pages");
	CHECK(mmap((void*)(bottom + page), page, PROT_NONE,
		MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0)
			== (void*)(bottom + page), "mmap(MAP_FIXED) over the heap's top");
	CHECK(raw_brk(0) == bottom + 2 * page, "the break moved: %#lx",
		(unsigned long)raw_brk(0));
	steps("overlay");
	child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		CHECK(raw_brk(0) == bottom + 2 * page, "the child's break %#lx",
			(unsigned long)raw_brk(0));
		steps("overlay child");
		_exit(0);
	}
	CHECK(waitpid(child, &status, 0) == child, "waitpid");
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"the child failed (status %#x)", status);
	printf("overlay\n");
	printf("ok\n");
	return 0;
}

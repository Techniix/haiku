/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * The i386 address layout against Wine's preloader (batch 18, R16 PR 4;
 * static glibc program, built for i386 only, as i386.wine_layout). It is
 * linked at 0x7d400000, where Wine's i386 wine-preloader is, so that its
 * own image is outside the ranges the preloader wants.
 *
 * Wine 10's loader/preloader.c (preload_info[], i386) reserves, before it
 * maps anything else, with mmap(MAP_FIXED | MAP_NORESERVE, PROT_NONE):
 *   0x00000000-0x00010000  low 64k (fails quietly where it is not user space)
 *   0x00010000-0x00110000  DOS area (Win16 and DOS only, not checked here:
 *                          below Renga's user space, a warning in Wine)
 *   0x00110000-0x68000000  low memory area (PE images, the Win32 heap)
 *   0x7f000000-0x82000000  top-down allocations, KUSER_SHARED_DATA
 *                          (0x7ffe0000), the virtual heap
 * MAP_FIXED replaces whatever is there, so anything Renguin put in those
 * ranges before the preloader runs (the stack, the vDSO) would be lost,
 * and whatever it puts there later (unhinted mmap(): ld-linux.so.2, which
 * the preloader maps itself, thread stacks, malloc arenas) takes the room
 * Windows programs need. Linux's default layout grows mmap() top-down
 * below the stack, so all of it lands above 0x82000000.
 *
 * One line per part, then "ok":
 *  free        at start, /proc/self/maps has nothing in either range
 *  first_mmap  an unhinted mmap() before any reservation lands above
 *              0x82000000 (bottom-up from 0x40000000 put it in the low
 *              area)
 *  reserve     the preloader's two reservations succeed
 *  mmap_above  64 unhinted anonymous mmap()s, one of 128 MiB and a private
 *              file mapping all land above 0x82000000, below 0xffffe000
 *  topdown     each later unhinted mapping lies below the one before
 *  hint        a hint inside a reservation is not honoured there: the
 *              mapping goes above 0x82000000; a free hint is honoured
 *  replace     MAP_FIXED over a range that wholly contains a mapping
 *              replaces it
 *  thread      a new thread's stack (glibc's mmap()) lies above 0x82000000
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define FLOOR	0x82000000UL
#define TOP		0xffffe000UL

static const struct {
	unsigned long	start;
	unsigned long	end;
} kRanges[] = {
	{ 0x00110000UL, 0x68000000UL },
	{ 0x7f000000UL, 0x82000000UL },
};

static int sFailures = 0;

static void
check(const char* name, int pass, const char* detail)
{
	if (pass)
		printf("%s\n", name);
	else {
		printf("%s FAIL: %s\n", name, detail);
		sFailures++;
	}
	fflush(stdout);
}


static int
above(const void* address, size_t size)
{
	unsigned long start = (unsigned long)address;
	return address != MAP_FAILED && start >= FLOOR && start + size <= TOP
		&& start + size > start;
}


static void*
thread_main(void* argument)
{
	volatile int local = 0;
	*(unsigned long*)argument = (unsigned long)&local;
	return NULL;
}


int
main(int argc __attribute__((unused)), char** argv)
{
	char detail[512] = "";

	// free: nothing of the program's own (its image is at 0x7d400000, its
	// break just above it) nor of the kernel's (stack, vDSO) in the ranges
	FILE* maps = fopen("/proc/self/maps", "r");
	int isFree = maps != NULL;
	if (maps == NULL)
		snprintf(detail, sizeof(detail), "no /proc/self/maps: %s",
			strerror(errno));
	char line[512];
	while (maps != NULL && fgets(line, sizeof(line), maps) != NULL) {
		unsigned long start, end;
		if (sscanf(line, "%lx-%lx", &start, &end) != 2)
			continue;
		for (size_t i = 0; i < sizeof(kRanges) / sizeof(kRanges[0]); i++) {
			if (start < kRanges[i].end && kRanges[i].start < end) {
				if (isFree) {
					line[strcspn(line, "\n")] = '\0';
					snprintf(detail, sizeof(detail), "in %#lx-%#lx: %s",
						kRanges[i].start, kRanges[i].end, line);
				}
				isFree = 0;
			}
		}
	}
	if (maps != NULL)
		fclose(maps);
	check("free", isFree, detail);

	// first_mmap
	void* first = mmap(NULL, 65536, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	snprintf(detail, sizeof(detail), "at %p", first);
	check("first_mmap", above(first, 65536), detail);

	// reserve, as the preloader does
	int reserved = 1;
	detail[0] = '\0';
	for (size_t i = 0; i < sizeof(kRanges) / sizeof(kRanges[0]); i++) {
		size_t size = kRanges[i].end - kRanges[i].start;
		void* got = mmap((void*)kRanges[i].start, size, PROT_NONE,
			MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
		if (got != (void*)kRanges[i].start) {
			snprintf(detail, sizeof(detail), "%#lx-%#lx: %p (%s)",
				kRanges[i].start, kRanges[i].end, got, strerror(errno));
			reserved = 0;
		}
	}
	if (!reserved) {
		// which part cannot be had: the first 1 MiB piece that fails
		for (size_t i = 0; i < sizeof(kRanges) / sizeof(kRanges[0]); i++) {
			for (unsigned long piece = kRanges[i].start;
					piece < kRanges[i].end; piece += 0x100000) {
				unsigned long size = kRanges[i].end - piece < 0x100000
					? kRanges[i].end - piece : 0x100000;
				void* got = mmap((void*)piece, size, PROT_NONE, MAP_FIXED
					| MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
				if (got != (void*)piece) {
					size_t length = strlen(detail);
					snprintf(detail + length, sizeof(detail) - length,
						"; first failing MiB %#lx (%s)", piece,
						strerror(errno));
					break;
				}
			}
		}
	}
	check("reserve", reserved, detail);

	// mmap_above and topdown
	int allAbove = 1, topDown = 1;
	unsigned long previous = (unsigned long)first;
	char topDownDetail[256] = "";
	detail[0] = '\0';
	for (int i = 0; i < 64; i++) {
		void* got = mmap(NULL, 256 * 1024, PROT_READ | PROT_WRITE,
			MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (!above(got, 256 * 1024) && allAbove) {
			snprintf(detail, sizeof(detail), "mapping %d at %p", i, got);
			allAbove = 0;
		}
		if (got != MAP_FAILED && (unsigned long)got >= previous && topDown) {
			snprintf(topDownDetail, sizeof(topDownDetail),
				"mapping %d at %p, the one before at %#lx", i, got, previous);
			topDown = 0;
		}
		previous = (unsigned long)got;
	}
	size_t bigSize = 128 * 1024 * 1024;
	void* big = mmap(NULL, bigSize, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	if (!above(big, bigSize) && allAbove) {
		snprintf(detail, sizeof(detail), "128 MiB at %p", big);
		allAbove = 0;
	}
	int fd = open(argv[0], O_RDONLY);
	void* file = fd >= 0 ? mmap(NULL, 8192, PROT_READ, MAP_PRIVATE, fd, 0)
		: MAP_FAILED;
	if (!above(file, 8192) && allAbove) {
		snprintf(detail, sizeof(detail), "file mapping at %p (%s)", file,
			fd < 0 ? "no file" : "mapped");
		allAbove = 0;
	}
	if (fd >= 0)
		close(fd);
	check("mmap_above", allAbove, detail);
	check("topdown", topDown, topDownDetail);

	// hint
	void* inReserved = mmap((void*)0x20000000, 65536, PROT_READ,
		MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	void* freeHint = mmap((void*)0x90000000, 65536, PROT_READ,
		MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	snprintf(detail, sizeof(detail), "hint 0x20000000: %p, hint 0x90000000: "
		"%p", inReserved, freeHint);
	check("hint", above(inReserved, 65536) && freeHint == (void*)0x90000000,
		detail);

	// replace: MAP_FIXED over a range that wholly contains a mapping (the
	// preloader's reservation over an early mapping; on the old layout
	// this failed with EINVAL)
	void* inner = mmap(NULL, 65536, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	void* outerWanted = inner != MAP_FAILED
		? (void*)(((unsigned long)inner & ~0xfffffUL) - 0x100000) : NULL;
	void* outer = inner != MAP_FAILED ? mmap(outerWanted, 0x300000, PROT_NONE,
		MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0)
		: MAP_FAILED;
	snprintf(detail, sizeof(detail), "inner %p, outer %p at %p (%s)", inner,
		outerWanted, outer, outer == MAP_FAILED ? strerror(errno) : "ok");
	check("replace", outer == outerWanted && outer != NULL, detail);

	// thread
	unsigned long stack = 0;
	pthread_t thread;
	int created = pthread_create(&thread, NULL, thread_main, &stack);
	if (created == 0)
		pthread_join(thread, NULL);
	snprintf(detail, sizeof(detail), "pthread_create %d, stack at %#lx",
		created, stack);
	check("thread", created == 0 && stack >= FLOOR && stack < TOP, detail);

	if (sFailures == 0)
		printf("ok\n");
	return sFailures == 0 ? 0 : 1;
}

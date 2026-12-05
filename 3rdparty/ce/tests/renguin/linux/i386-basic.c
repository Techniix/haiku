/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * An i386 Linux program without libc (batch 18, roadmap R13b PR 2): the
 * first i386 calls through int $0x80, with i386 numbers and the arguments
 * in ebx, ecx, edx, esi, edi, ebp. One line per check, then "ok".
 *
 *  ids        getpid() and gettid() are equal and positive
 *  uname      the machine is "x86_64" (a 32-bit program on a 64-bit
 *             kernel, as on Linux without PER_LINUX32)
 *  mmap2      an anonymous mapping lies below 4 GiB and is writable;
 *             munmap() frees it
 *  brk        the program break grows and the new memory is writable
 *  files      open("/dev/null"), write() to it, close()
 *  enosys     an unknown call number is -ENOSYS
 */

#define I386_EXIT_GROUP	252
#define I386_WRITE		4
#define I386_OPEN		5
#define I386_CLOSE		6
#define I386_GETPID		20
#define I386_BRK		45
#define I386_MUNMAP		91
#define I386_UNAME		122
#define I386_MMAP2		192
#define I386_GETTID		224

static long
call(long nr, long a, long b, long c, long d, long e, long f)
{
	long result;
	__asm__ volatile(
		"push %%ebp\n\t"
		"mov %7, %%ebp\n\t"
		"int $0x80\n\t"
		"pop %%ebp"
		: "=a"(result)
		: "a"(nr), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e), "m"(f)
		: "memory");
	return result;
}

static unsigned
length(const char* text)
{
	unsigned n = 0;
	while (text[n] != '\0')
		n++;
	return n;
}

static void
say(const char* text)
{
	call(I386_WRITE, 1, (long)text, length(text), 0, 0, 0);
	call(I386_WRITE, 1, (long)"\n", 1, 0, 0, 0);
}

static int
same(const char* a, const char* b)
{
	while (*a != '\0' && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static char sUname[6 * 65];

void
start(void)
{
	long pid = call(I386_GETPID, 0, 0, 0, 0, 0, 0);
	long tid = call(I386_GETTID, 0, 0, 0, 0, 0, 0);
	say(pid > 0 && pid == tid ? "ids" : "ids: FAIL");

	long result = call(I386_UNAME, (long)sUname, 0, 0, 0, 0, 0);
	say(result == 0 && same(sUname + 4 * 65, "x86_64") ? "uname"
		: "uname: FAIL");

	/* PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS */
	long map = call(I386_MMAP2, 0, 8192, 3, 0x22, -1, 0);
	int mapOk = map != 0 && (unsigned long)map < 0xfffff000UL;
	if (mapOk) {
		((volatile char*)map)[0] = 1;
		((volatile char*)map)[8191] = 2;
		mapOk = call(I386_MUNMAP, map, 8192, 0, 0, 0, 0) == 0;
	}
	say(mapOk ? "mmap2" : "mmap2: FAIL");

	long start = call(I386_BRK, 0, 0, 0, 0, 0, 0);
	long end = call(I386_BRK, start + 65536, 0, 0, 0, 0, 0);
	int brkOk = start > 0 && end == start + 65536;
	if (brkOk)
		((volatile char*)start)[65535] = 3;
	say(brkOk ? "brk" : "brk: FAIL");

	long fd = call(I386_OPEN, (long)"/dev/null", 1, 0, 0, 0, 0);
	int filesOk = fd >= 0
		&& call(I386_WRITE, fd, (long)"x", 1, 0, 0, 0) == 1
		&& call(I386_CLOSE, fd, 0, 0, 0, 0, 0) == 0;
	say(filesOk ? "files" : "files: FAIL");

	say(call(0x7ff, 0, 0, 0, 0, 0, 0) == -38 ? "enosys" : "enosys: FAIL");

	say("ok");
	call(I386_EXIT_GROUP, 0, 0, 0, 0, 0, 0);
}

__asm__(
	".globl _start\n"
	"_start:\n"
	"	andl $-16, %esp\n"
	"	call start\n"
	"	hlt\n");

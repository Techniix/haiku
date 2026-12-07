/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Renguin test (batch 18, roadmap R13b PR 5): a dynamically linked i386
 * program, built with -m32 against Debian 13's i386 glibc (libc6:i386,
 * pinned in root/debian-i386.pins) and run in the i386 test root through
 * chroot(), as debian/glibc-check is in the Debian root. One line per
 * check ("<name> ok" or "<name> FAIL: ..."), then "ok".
 *
 *  hello      argc, argv and the environment through ld-linux.so.2, a
 *             thread-local variable in the main thread and in a second
 *             thread (static TLS through %gs, set_thread_area)
 *  auxv       the i386 auxiliary vector: AT_SYSINFO (__kernel_vsyscall),
 *             AT_SYSINFO_EHDR (the vDSO), AT_BASE (the loader, below
 *             4 GiB), AT_PLATFORM "i686", AT_HWCAP with the FPU bit
 *  vdso       the vDSO's ELF image is a 32-bit one whose dynamic symbols
 *             name __kernel_vsyscall at AT_SYSINFO, __vdso_clock_gettime
 *             and __vdso_time; calling them gives the system call's time
 *  vsyscall   getpid() through `call *AT_SYSINFO` (int $0x80 there)
 *  dlopen     libm.so.6 by soname (the multiarch search path), and the
 *             test's own libplugin32.so with a thread-local variable of
 *             its own (dynamic TLS)
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <gnu/libc-version.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static int sFailures = 0;
static char sDetail[256];

static void
check(const char* name, int pass)
{
	if (pass)
		printf("%s ok\n", name);
	else {
		printf("%s FAIL: %s\n", name, sDetail);
		sFailures++;
	}
	sDetail[0] = '\0';
}

static __thread int sThreadValue = 7;

static void*
thread_main(void* argument)
{
	int before = sThreadValue;
	sThreadValue = (int)(long)argument;
	return (void*)(long)(before * 100 + sThreadValue);
}


/*!	Looks \a name up in the dynamic symbols of the 32-bit ELF image at
	\a base (the vDSO: one PT_LOAD at its link address 0, so addresses are
	offsets).
*/
static void*
vdso_symbol(uintptr_t base, const char* name)
{
	const Elf32_Ehdr* ehdr = (const Elf32_Ehdr*)base;
	const Elf32_Phdr* phdrs = (const Elf32_Phdr*)(base + ehdr->e_phoff);
	const Elf32_Dyn* dynamic = NULL;
	for (int i = 0; i < ehdr->e_phnum; i++) {
		if (phdrs[i].p_type == PT_DYNAMIC)
			dynamic = (const Elf32_Dyn*)(base + phdrs[i].p_vaddr);
	}
	if (dynamic == NULL)
		return NULL;
	const Elf32_Sym* symbols = NULL;
	const char* strings = NULL;
	const Elf32_Word* hash = NULL;
	for (; dynamic->d_tag != DT_NULL; dynamic++) {
		if (dynamic->d_tag == DT_SYMTAB)
			symbols = (const Elf32_Sym*)(base + dynamic->d_un.d_ptr);
		else if (dynamic->d_tag == DT_STRTAB)
			strings = (const char*)(base + dynamic->d_un.d_ptr);
		else if (dynamic->d_tag == DT_HASH)
			hash = (const Elf32_Word*)(base + dynamic->d_un.d_ptr);
	}
	if (symbols == NULL || strings == NULL || hash == NULL)
		return NULL;
	for (Elf32_Word i = 0; i < hash[1]; i++) {
		if (symbols[i].st_shndx != SHN_UNDEF
			&& strcmp(strings + symbols[i].st_name, name) == 0) {
			return (void*)(base + symbols[i].st_value);
		}
	}
	return NULL;
}


int
main(int argc, char** argv)
{
	// hello
	pthread_t thread;
	void* result = NULL;
	int created = pthread_create(&thread, NULL, thread_main, (void*)9L);
	if (created == 0)
		pthread_join(thread, &result);
	const char* env = getenv("RENGUIN_TEST_ENV");
	snprintf(sDetail, sizeof(sDetail), "argc %d arg %s tls %d env %s "
		"thread %d (%ld) glibc %s", argc, argc > 1 ? argv[1] : "-",
		sThreadValue, env != NULL ? env : "-", created, (long)result,
		gnu_get_libc_version());
	check("hello", argc == 2 && strcmp(argv[1], "x") == 0
		&& sThreadValue == 7 && env != NULL && strcmp(env, "1") == 0
		&& created == 0 && (long)result == 709
		&& strcmp(gnu_get_libc_version(), "2.41") == 0);

	// auxv
	unsigned long sysinfo = getauxval(AT_SYSINFO);
	unsigned long ehdr = getauxval(AT_SYSINFO_EHDR);
	unsigned long base = getauxval(AT_BASE);
	const char* platform = (const char*)getauxval(AT_PLATFORM);
	unsigned long hwcap = getauxval(AT_HWCAP);
	snprintf(sDetail, sizeof(sDetail), "sysinfo %#lx ehdr %#lx base %#lx "
		"platform %s hwcap %#lx", sysinfo, ehdr, base,
		platform != NULL ? platform : "-", hwcap);
	check("auxv", sysinfo != 0 && ehdr != 0 && base != 0
		&& sysinfo > ehdr && sysinfo - ehdr < 0x10000
		&& platform != NULL && strcmp(platform, "i686") == 0
		&& (hwcap & 1) != 0);

	// vdso
	if (ehdr != 0 && memcmp((void*)ehdr, ELFMAG, SELFMAG) == 0
		&& ((unsigned char*)ehdr)[EI_CLASS] == ELFCLASS32) {
		void* vsyscall = vdso_symbol(ehdr, "__kernel_vsyscall");
		int (*vdsoClock)(clockid_t, struct timespec*)
			= (int (*)(clockid_t, struct timespec*))vdso_symbol(ehdr,
				"__vdso_clock_gettime");
		long (*vdsoTime)(long*) = (long (*)(long*))vdso_symbol(ehdr,
			"__vdso_time");
		struct timespec viaVdso = {0, 0}, viaCall = {0, 0};
		long seconds = 0;
		int clockResult = -1;
		if (vdsoClock != NULL && vdsoTime != NULL) {
			clockResult = vdsoClock(CLOCK_REALTIME, &viaVdso);
			seconds = vdsoTime(NULL);
			clock_gettime(CLOCK_REALTIME, &viaCall);
		}
		snprintf(sDetail, sizeof(sDetail), "__kernel_vsyscall %p (AT_SYSINFO "
			"%#lx) clock %p (%d: %ld) time %p (%ld) call %ld", vsyscall,
			sysinfo, (void*)vdsoClock, clockResult, (long)viaVdso.tv_sec,
			(void*)vdsoTime, seconds, (long)viaCall.tv_sec);
		check("vdso", vsyscall != NULL
			&& (unsigned long)vsyscall == sysinfo && clockResult == 0
			&& viaCall.tv_sec - viaVdso.tv_sec <= 1
			&& viaCall.tv_sec >= viaVdso.tv_sec
			&& viaCall.tv_sec - seconds <= 1 && viaCall.tv_sec >= seconds);
	} else {
		snprintf(sDetail, sizeof(sDetail), "no 32-bit ELF image at %#lx",
			ehdr);
		check("vdso", 0);
	}

	// vsyscall
	long pid = -1;
	if (sysinfo != 0) {
		__asm__ volatile("call *%1" : "=a"(pid)
			: "r"(sysinfo), "0"((long)SYS_getpid) : "memory", "cc");
	}
	snprintf(sDetail, sizeof(sDetail), "through AT_SYSINFO %ld, getpid %ld",
		pid, (long)getpid());
	check("vsyscall", pid == (long)getpid());

	// dlopen
	void* libm = dlopen("libm.so.6", RTLD_NOW);
	double (*cosine)(double) = libm != NULL
		? (double (*)(double))dlsym(libm, "cos") : NULL;
	void* plugin = dlopen("/opt/renguin-tests/libplugin32.so", RTLD_NOW);
	int (*pluginValue)(int) = plugin != NULL
		? (int (*)(int))dlsym(plugin, "plugin_value") : NULL;
	int first = pluginValue != NULL ? pluginValue(1) : -1;
	int second = pluginValue != NULL ? pluginValue(2) : -1;
	snprintf(sDetail, sizeof(sDetail), "libm %p cos %p plugin %p (%s) "
		"values %d %d", libm, (void*)cosine, plugin,
		plugin == NULL ? dlerror() : "", first, second);
	check("dlopen", cosine != NULL && cosine(0.0) == 1.0 && first == 6
		&& second == 8);

	if (sFailures == 0)
		printf("ok\n");
	return sFailures == 0 ? 0 : 1;
}

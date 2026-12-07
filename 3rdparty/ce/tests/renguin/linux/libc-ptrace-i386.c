/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * ptrace of i386 tracees by a 64-bit tracer (batch 18, roadmap R13b PR 5;
 * security model section 5): the registers as Linux shows them, and no
 * register write that changes which ABI a call is checked and run as.
 * Runs i386-regs and write32 from its own directory. One line per check,
 * then "ok".
 *
 *  regs64       PTRACE_GETREGS at i386-regs' getpid() enter-stop: the
 *               x86-64 struct user_regs_struct with the i386 values
 *               zero-extended, cs 0x23 and ss, ds, es 0x2b (Linux's
 *               __USER32_CS and __USER_DS), gs 0x63, fs 0, fs_base 0,
 *               gs_base the TLS block, r8-r15 0, rip and rsp below 4 GiB
 *  regset32     PTRACE_GETREGSET NT_PRSTATUS: the i386 struct
 *               user_regs_struct (68 bytes, as Linux gives a compat
 *               tracee's), the same values
 *  peekuser     PTRACE_PEEKUSER of cs and gs in the x86-64 struct user
 *  thread_area  PTRACE_GET_THREAD_AREA: entry 12 as i386-regs set it,
 *               13 empty, 11 EINVAL
 *  refused      SETREGS with cs 0x33 (64-bit code), ss 0x23, a kernel
 *               ds (0x10), gs naming an unused TLS entry (0x6b), or rip
 *               at 4 GiB; POKEUSER cs 0x33; SETREGSET with xcs 0x33: each
 *               EIO, and the registers are as they were
 *  setregs      SETREGS with fs 0x63 and SETREGSET with xgs 0 are taken
 *  tracee       (i386-regs' line) the tracee has fs 0x63 and gs 0 when it
 *               runs again, and the result 0x12345 the tracer set at the
 *               exit stop
 *  cs_seccomp   (review of #130, note 1) write32 under a filter that
 *               refuses the i386 write (AUDIT_ARCH_I386, 4) with EPERM: at
 *               its enter-stop the tracer's SETREGS with cs 0x33 and
 *               orig_rax 1 (x86-64 write) and POKEUSER cs 0x33 are EIO; the
 *               call is still the i386 write to seccomp (EPERM, exit 1)
 *  cs_seccomp64 the other way: a 64-bit child whose filter refuses the
 *               x86-64 getpid (39) with EPERM; SETREGS with cs 0x23 at its
 *               enter-stop is EIO, getpid() fails with EPERM
 */

#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef NT_PRSTATUS
#	define NT_PRSTATUS 1
#endif
#ifndef PT_GET_THREAD_AREA
#	define PT_GET_THREAD_AREA	25
#endif

// the i386 struct user_regs_struct
struct i386_regs {
	uint32_t	ebx, ecx, edx, esi, edi, ebp, eax;
	uint32_t	xds, xes, xfs, xgs, orig_eax, eip, xcs, eflags, esp, xss;
};

struct user_desc32 {
	uint32_t	entry_number;
	uint32_t	base_addr;
	uint32_t	limit;
	uint32_t	flags;
};

static char sDirectory[PATH_MAX];
static char sFailure[256];
static int sFailed;


#define EXPECT(condition, ...) \
	do { \
		if (!(condition) && sFailure[0] == '\0') \
			snprintf(sFailure, sizeof(sFailure), __VA_ARGS__); \
	} while (0)


static void
result(const char* name)
{
	if (sFailure[0] == '\0')
		printf("%s\n", name);
	else {
		printf("%s: %s\n", name, sFailure);
		sFailed = 1;
	}
	sFailure[0] = '\0';
}


static void
program_path(char* path, size_t size, const char* name)
{
	snprintf(path, size, "%.4000s/%s", sDirectory, name);
}


static int
install(struct sock_filter* code, unsigned short count)
{
	struct sock_fprog program = { count, code };
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
		return -1;
	return syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program);
}


/*!	Resumes \a child with PTRACE_SYSCALL until a syscall-enter-stop of
	(\a arch, \a nr). Returns 0, or -1 when the child ended or stopped
	otherwise too often.
*/
static int
run_to_entry(pid_t child, uint32_t arch, uint64_t nr)
{
	for (int i = 0; i < 40; i++) {
		int status;
		if (ptrace(PTRACE_SYSCALL, child, 0, 0) != 0)
			return -1;
		if (waitpid(child, &status, 0) != child || !WIFSTOPPED(status))
			return -1;
		if (WSTOPSIG(status) != (SIGTRAP | 0x80))
			continue;
		struct __ptrace_syscall_info info;
		memset(&info, 0, sizeof(info));
		long size = ptrace(PTRACE_GET_SYSCALL_INFO, child,
			(void*)sizeof(info), &info);
		if (size > 0 && info.op == PTRACE_SYSCALL_INFO_ENTRY
			&& info.arch == arch && info.entry.nr == nr) {
			return 0;
		}
	}
	return -1;
}


static pid_t
start_traced(const char* program, struct sock_filter* filter,
	unsigned short count)
{
	fflush(stdout);
	pid_t child = fork();
	if (child == 0) {
		ptrace(PTRACE_TRACEME, 0, 0, 0);
		raise(SIGSTOP);
		if (filter != NULL && install(filter, count) != 0)
			_exit(90);
		char path[PATH_MAX];
		program_path(path, sizeof(path), program);
		execl(path, path, (char*)NULL);
		_exit(91);
	}
	int status;
	waitpid(child, &status, 0);
	ptrace(PTRACE_SETOPTIONS, child, 0, PTRACE_O_TRACESYSGOOD
		| PTRACE_O_EXITKILL);
	return child;
}


static long
set_regs(pid_t child, const struct user_regs_struct* regs)
{
	errno = 0;
	long value = ptrace(PTRACE_SETREGS, child, 0, regs);
	return value == 0 ? 0 : -errno;
}


static void
check_regs(void)
{
	pid_t child = start_traced("i386-regs", NULL, 0);
	if (run_to_entry(child, AUDIT_ARCH_I386, 20) != 0) {
		printf("regs64: no i386 getpid() enter-stop\n");
		kill(child, SIGKILL);
		waitpid(child, NULL, 0);
		sFailed = 1;
		return;
	}

	// regs64
	struct user_regs_struct regs;
	memset(&regs, 0xff, sizeof(regs));
	EXPECT(ptrace(PTRACE_GETREGS, child, 0, &regs) == 0, "GETREGS: %s",
		strerror(errno));
	uint64_t block = regs.rcx;
	EXPECT(regs.cs == 0x23 && regs.ss == 0x2b && regs.ds == 0x2b
		&& regs.es == 0x2b, "cs %#llx ss %#llx ds %#llx es %#llx",
		regs.cs, regs.ss, regs.ds, regs.es);
	EXPECT(regs.gs == 0x63 && regs.fs == 0 && regs.fs_base == 0
		&& regs.gs_base == block, "fs %#llx gs %#llx fs_base %#llx gs_base "
		"%#llx (block %#llx)", regs.fs, regs.gs, regs.fs_base, regs.gs_base,
		(unsigned long long)block);
	EXPECT(regs.rbx == 0x11111111 && regs.rdx == 0x63
		&& regs.rsi == 0x44444444 && regs.rdi == 0x55555555
		&& regs.orig_rax == 20
		&& block != 0 && block < 0x100000000ULL,
		"rbx %#llx rcx %#llx rdx %#llx rsi %#llx rdi %#llx orig_rax %lld",
		regs.rbx, regs.rcx, regs.rdx, regs.rsi, regs.rdi, regs.orig_rax);
	EXPECT(regs.r8 == 0 && regs.r9 == 0 && regs.r10 == 0 && regs.r11 == 0
		&& regs.r12 == 0 && regs.r13 == 0 && regs.r14 == 0 && regs.r15 == 0,
		"r8-r15 not 0 (r8 %#llx r11 %#llx)", regs.r8, regs.r11);
	EXPECT(regs.rip != 0 && regs.rip < 0x100000000ULL && regs.rsp != 0
		&& regs.rsp < 0x100000000ULL, "rip %#llx rsp %#llx", regs.rip,
		regs.rsp);
	result("regs64");
	struct user_regs_struct original = regs;

	// regset32
	uint8_t buffer[sizeof(struct user_regs_struct)];
	memset(buffer, 0xff, sizeof(buffer));
	struct iovec vector = { buffer, sizeof(buffer) };
	EXPECT(ptrace(PTRACE_GETREGSET, child, (void*)NT_PRSTATUS, &vector) == 0,
		"GETREGSET: %s", strerror(errno));
	struct i386_regs regs32;
	memcpy(&regs32, buffer, sizeof(regs32));
	EXPECT(vector.iov_len == sizeof(struct i386_regs), "size %zu",
		vector.iov_len);
	EXPECT(regs32.ebx == 0x11111111 && regs32.ecx == (uint32_t)block
		&& regs32.edi == 0x55555555 && regs32.orig_eax == 20
		&& regs32.eip == (uint32_t)original.rip
		&& regs32.esp == (uint32_t)original.rsp,
		"ebx %#x ecx %#x edi %#x orig_eax %d eip %#x esp %#x", regs32.ebx,
		regs32.ecx, regs32.edi, regs32.orig_eax, regs32.eip, regs32.esp);
	EXPECT(regs32.xcs == 0x23 && regs32.xss == 0x2b && regs32.xds == 0x2b
		&& regs32.xes == 0x2b && regs32.xfs == 0 && regs32.xgs == 0x63,
		"xcs %#x xss %#x xds %#x xes %#x xfs %#x xgs %#x", regs32.xcs,
		regs32.xss, regs32.xds, regs32.xes, regs32.xfs, regs32.xgs);
	result("regset32");

	// peekuser
	errno = 0;
	long cs = ptrace(PTRACE_PEEKUSER, child,
		(void*)offsetof(struct user_regs_struct, cs), 0);
	long gs = ptrace(PTRACE_PEEKUSER, child,
		(void*)offsetof(struct user_regs_struct, gs), 0);
	EXPECT(errno == 0 && cs == 0x23 && gs == 0x63, "cs %#lx gs %#lx (%s)",
		cs, gs, strerror(errno));
	result("peekuser");

	// thread_area
	struct user_desc32 desc;
	memset(&desc, 0xff, sizeof(desc));
	long area = ptrace(PT_GET_THREAD_AREA, child, (void*)12, &desc);
	EXPECT(area == 0 && desc.entry_number == 12
		&& desc.base_addr == (uint32_t)block && desc.limit == 0xfffff
		&& (desc.flags & 0x7f) == 0x11, "12: %ld (%s) entry %u base %#x "
		"limit %#x flags %#x", area, strerror(errno), desc.entry_number,
		desc.base_addr, desc.limit, desc.flags);
	memset(&desc, 0xff, sizeof(desc));
	area = ptrace(PT_GET_THREAD_AREA, child, (void*)13, &desc);
	// an empty entry: read_exec_only and seg_not_present, base and limit 0
	EXPECT(area == 0 && desc.entry_number == 13 && desc.base_addr == 0
		&& desc.limit == 0 && (desc.flags & 0x28) == 0x28,
		"13: %ld entry %u base %#x limit %#x flags %#x", area,
		desc.entry_number, desc.base_addr, desc.limit, desc.flags);
	errno = 0;
	area = ptrace(PT_GET_THREAD_AREA, child, (void*)11, &desc);
	EXPECT(area == -1 && errno == EINVAL, "11: %ld (%s)", area,
		strerror(errno));
	result("thread_area");

	// refused
	static const struct {
		const char*	what;
		size_t		offset;
		uint64_t	value;
	} kRefused[] = {
		{ "cs 0x33", offsetof(struct user_regs_struct, cs), 0x33 },
		{ "ss 0x23", offsetof(struct user_regs_struct, ss), 0x23 },
		{ "ds 0x10", offsetof(struct user_regs_struct, ds), 0x10 },
		{ "gs 0x6b", offsetof(struct user_regs_struct, gs), 0x6b },
		{ "rip 4G", offsetof(struct user_regs_struct, rip), 0x100000000ULL },
	};
	for (size_t i = 0; i < sizeof(kRefused) / sizeof(kRefused[0]); i++) {
		regs = original;
		memcpy((uint8_t*)&regs + kRefused[i].offset, &kRefused[i].value, 8);
		long refused = set_regs(child, &regs);
		EXPECT(refused == -EIO, "SETREGS %s: %ld", kRefused[i].what, refused);
	}
	errno = 0;
	long poked = ptrace(PTRACE_POKEUSER, child,
		(void*)offsetof(struct user_regs_struct, cs), (void*)0x33);
	EXPECT(poked == -1 && errno == EIO, "POKEUSER cs 0x33: %ld (%s)", poked,
		strerror(errno));
	regs32.xcs = 0x33;
	memcpy(buffer, &regs32, sizeof(regs32));
	vector.iov_base = buffer;
	vector.iov_len = sizeof(regs32);
	errno = 0;
	long set = ptrace(PTRACE_SETREGSET, child, (void*)NT_PRSTATUS, &vector);
	EXPECT(set == -1 && errno == EIO, "SETREGSET xcs 0x33: %ld (%s)", set,
		strerror(errno));
	memset(&regs, 0, sizeof(regs));
	ptrace(PTRACE_GETREGS, child, 0, &regs);
	EXPECT(memcmp(&regs, &original, sizeof(regs)) == 0,
		"changed: cs %#llx ss %#llx ds %#llx gs %#llx rip %#llx", regs.cs,
		regs.ss, regs.ds, regs.gs, regs.rip);
	result("refused");

	// setregs
	regs = original;
	regs.fs = 0x63;
	long taken = set_regs(child, &regs);
	EXPECT(taken == 0, "SETREGS fs 0x63: %ld", taken);
	vector.iov_base = buffer;
	vector.iov_len = sizeof(buffer);
	ptrace(PTRACE_GETREGSET, child, (void*)NT_PRSTATUS, &vector);
	memcpy(&regs32, buffer, sizeof(regs32));
	regs32.xgs = 0;
	memcpy(buffer, &regs32, sizeof(regs32));
	vector.iov_len = sizeof(regs32);
	errno = 0;
	set = ptrace(PTRACE_SETREGSET, child, (void*)NT_PRSTATUS, &vector);
	EXPECT(set == 0, "SETREGSET xgs 0: %ld (%s)", set, strerror(errno));
	memset(&regs, 0xff, sizeof(regs));
	ptrace(PTRACE_GETREGS, child, 0, &regs);
	EXPECT(regs.fs == 0x63 && regs.gs == 0 && regs.fs_base == block
		&& regs.gs_base == 0 && regs.rbx == 0x11111111,
		"fs %#llx gs %#llx fs_base %#llx gs_base %#llx rbx %#llx", regs.fs,
		regs.gs, regs.fs_base, regs.gs_base, regs.rbx);
	result("setregs");

	// to the exit stop: the result
	int status;
	if (ptrace(PTRACE_SYSCALL, child, 0, 0) == 0
		&& waitpid(child, &status, 0) == child && WIFSTOPPED(status)
		&& ptrace(PTRACE_GETREGS, child, 0, &regs) == 0) {
		regs.rax = 0x12345;
		set_regs(child, &regs);
	}
	fflush(stdout);
	ptrace(PTRACE_CONT, child, 0, 0);
	if (waitpid(child, &status, 0) != child || !WIFEXITED(status)
		|| WEXITSTATUS(status) != 0) {
		printf("tracee: status %#x\n", status);
		sFailed = 1;
	}
}


static void
check_cs_seccomp(void)
{
	struct sock_filter code[] = {
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_I386, 0, 3),
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 4, 0, 1),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
	};
	pid_t child = start_traced("write32", code, 6);
	if (run_to_entry(child, AUDIT_ARCH_I386, 4) != 0) {
		printf("cs_seccomp: no i386 write() enter-stop\n");
		kill(child, SIGKILL);
		waitpid(child, NULL, 0);
		sFailed = 1;
		return;
	}
	struct user_regs_struct regs;
	ptrace(PTRACE_GETREGS, child, 0, &regs);
	struct user_regs_struct changed = regs;
	changed.cs = 0x33;
	changed.orig_rax = 1;
	long refused = set_regs(child, &changed);
	EXPECT(refused == -EIO, "SETREGS cs 0x33: %ld", refused);
	errno = 0;
	long poked = ptrace(PTRACE_POKEUSER, child,
		(void*)offsetof(struct user_regs_struct, cs), (void*)0x33);
	EXPECT(poked == -1 && errno == EIO, "POKEUSER cs 0x33: %ld (%s)", poked,
		strerror(errno));
	struct __ptrace_syscall_info info;
	memset(&info, 0, sizeof(info));
	ptrace(PTRACE_GET_SYSCALL_INFO, child, (void*)sizeof(info), &info);
	EXPECT(info.arch == AUDIT_ARCH_I386 && info.entry.nr == 4,
		"syscall info: arch %#x nr %llu", info.arch,
		(unsigned long long)info.entry.nr);
	ptrace(PTRACE_DETACH, child, 0, 0);
	int status;
	waitpid(child, &status, 0);
	EXPECT(WIFEXITED(status) && WEXITSTATUS(status) == 1,
		"write32's status %#x (1: its i386 write refused)", status);
	result("cs_seccomp");
}


static void
check_cs_seccomp64(void)
{
	fflush(stdout);
	pid_t child = fork();
	if (child == 0) {
		struct sock_filter code[] = {
			BPF_STMT(BPF_LD | BPF_W | BPF_ABS,
				offsetof(struct seccomp_data, arch)),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 0, 3),
			BPF_STMT(BPF_LD | BPF_W | BPF_ABS,
				offsetof(struct seccomp_data, nr)),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getpid, 0, 1),
			BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
			BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
		};
		ptrace(PTRACE_TRACEME, 0, 0, 0);
		raise(SIGSTOP);
		if (install(code, 6) != 0)
			_exit(90);
		long pid = syscall(SYS_getpid);
		_exit(pid == -1 && errno == EPERM ? 7 : 8);
	}
	int status;
	waitpid(child, &status, 0);
	ptrace(PTRACE_SETOPTIONS, child, 0, PTRACE_O_TRACESYSGOOD
		| PTRACE_O_EXITKILL);
	if (run_to_entry(child, AUDIT_ARCH_X86_64, SYS_getpid) != 0) {
		printf("cs_seccomp64: no getpid() enter-stop\n");
		kill(child, SIGKILL);
		waitpid(child, NULL, 0);
		sFailed = 1;
		return;
	}
	struct user_regs_struct regs;
	ptrace(PTRACE_GETREGS, child, 0, &regs);
	EXPECT(regs.cs == 0x33, "cs %#llx", regs.cs);
	regs.cs = 0x23;
	long refused = set_regs(child, &regs);
	EXPECT(refused == -EIO, "SETREGS cs 0x23: %ld", refused);
	ptrace(PTRACE_DETACH, child, 0, 0);
	waitpid(child, &status, 0);
	EXPECT(WIFEXITED(status) && WEXITSTATUS(status) == 7,
		"status %#x (7: getpid refused)", status);
	result("cs_seccomp64");
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	ssize_t length = readlink("/proc/self/exe", sDirectory,
		sizeof(sDirectory) - 1);
	if (length <= 0)
		return 2;
	sDirectory[length] = '\0';
	char* slash = strrchr(sDirectory, '/');
	if (slash == NULL)
		return 2;
	*slash = '\0';

	check_regs();
	check_cs_seccomp();
	check_cs_seccomp64();
	if (sFailed)
		return 1;
	printf("ok\n");
	return 0;
}

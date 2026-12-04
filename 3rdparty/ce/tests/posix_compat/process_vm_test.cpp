/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest conformance test for process_vm_readv() and process_vm_writev()
	as a native Renga API (roadmap F-69, decision A-8; the kernel side is
	shared with Renguin's ptrace(), R7). Checks what Linux documents in
	process_vm_readv(2): a transfer to and from a child, vectors on both
	sides, a partial transfer that stops at the first remote vector that
	fails, EFAULT when nothing was transferred, EINVAL for flags and for
	more than IOV_MAX vectors, ESRCH for no such process, EPERM for the
	kernel team; and that a read-only page of the target is not written
	(no FOLL_FORCE for these calls). Output format: see
	3rdparty/ce/README.md.

	The calls are looked up at run time (weak symbols), so that the test
	also builds and runs on a libroot without them, and fails there.
*/


#include <OS.h>

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>


#define SUITE "process_vm"

extern "C" {
ssize_t process_vm_readv(pid_t pid, const struct iovec* local,
	unsigned long localCount, const struct iovec* remote,
	unsigned long remoteCount, unsigned long flags) __attribute__((weak));
ssize_t process_vm_writev(pid_t pid, const struct iovec* local,
	unsigned long localCount, const struct iovec* remote,
	unsigned long remoteCount, unsigned long flags) __attribute__((weak));
}


static int sFailures = 0;
static volatile long sValue = 0x1122334455667788L;
static volatile long sSecond = 0x0102030405060708L;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[256];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);

	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


//! -errno for a failed call
static long
call(ssize_t result)
{
	return result < 0 ? -errno : result;
}


int
main()
{
	printf("CE-SUITE " SUITE " START\n");
	fflush(stdout);

	bool present = process_vm_readv != NULL && process_vm_writev != NULL;
	report("api", present, "%s", present ? "" : "not in libroot");
	if (!present) {
		printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
		return 1;
	}

	// a read-only page of our own, which the child inherits
	long* readOnly = (long*)mmap(NULL, B_PAGE_SIZE, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	*readOnly = 77;
	mprotect(readOnly, B_PAGE_SIZE, PROT_READ);

	int toChild[2], fromChild[2];
	pipe(toChild);
	pipe(fromChild);
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		sValue = 0x7777;
		char byte = 1;
		write(fromChild[1], &byte, 1);
		read(toChild[0], &byte, 1);
		_exit(sValue == 0x8888 && sSecond == 0x9999 ? 0 : 1);
	}
	char byte;
	read(fromChild[0], &byte, 1);

	long value = 0;
	struct iovec local = { &value, sizeof(value) };
	struct iovec remote[2] = { { (void*)&sValue, sizeof(long) },
		{ (void*)16, sizeof(long) } };
	long result = call(process_vm_readv(pid, &local, 1, remote, 1, 0));
	report("read", result == 8 && value == 0x7777, "%ld bytes, %#lx", result,
		value);

	// two local vectors, two remote ones
	long pair[2] = { 0, 0 };
	struct iovec localPair[2] = { { &pair[0], sizeof(long) },
		{ &pair[1], sizeof(long) } };
	struct iovec remotePair[2] = { { (void*)&sValue, sizeof(long) },
		{ (void*)&sSecond, sizeof(long) } };
	result = call(process_vm_readv(pid, localPair, 2, remotePair, 2, 0));
	report("vectors", result == 16 && pair[0] == 0x7777
		&& pair[1] == 0x0102030405060708L, "%ld bytes", result);

	long both[2] = { 0, 0 };
	struct iovec localBoth = { both, sizeof(both) };
	result = call(process_vm_readv(pid, &localBoth, 1, remote, 2, 0));
	report("partial", result == 8, "%ld (want 8: the second vector faults)",
		result);
	result = call(process_vm_readv(pid, &local, 1, remote + 1, 1, 0));
	report("efault", result == -EFAULT, "%ld", result);
	struct iovec badLocal = { (void*)16, sizeof(long) };
	result = call(process_vm_readv(pid, &badLocal, 1, remote, 1, 0));
	report("efault_local", result == -EFAULT, "%ld", result);
	result = call(process_vm_readv(pid, &local, 1, remote, 1, 1));
	report("flags", result == -EINVAL, "%ld", result);
	result = call(process_vm_readv(pid, &local, 1025, remote, 1, 0));
	report("iov_max", result == -EINVAL, "%ld", result);
	result = call(process_vm_readv(pid, &local, 1, remote, 0, 0));
	report("empty", result == 0, "%ld", result);
	result = call(process_vm_readv(0x3ffffff0, &local, 1, remote, 1, 0));
	report("esrch", result == -ESRCH, "%ld", result);
	result = call(process_vm_readv(1, &local, 1, remote, 1, 0));
	report("kernel_team", result == -EPERM, "%ld", result);
	result = call(process_vm_readv(getpid(), &local, 1, remote, 1, 0));
	report("self", result == 8 && value == sValue, "%ld", result);

	// writes: two remote vectors from one local one
	long values[2] = { 0x8888, 0x9999 };
	struct iovec localValues = { values, sizeof(values) };
	result = call(process_vm_writev(pid, &localValues, 1, remotePair, 2, 0));
	report("write", result == 16, "%ld bytes", result);

	// a read-only page is not written (Linux uses no FOLL_FORCE here)
	long seven = 7;
	struct iovec localSeven = { &seven, sizeof(seven) };
	struct iovec remoteReadOnly = { readOnly, sizeof(long) };
	result = call(process_vm_writev(pid, &localSeven, 1, &remoteReadOnly, 1,
		0));
	long check = 0;
	struct iovec localCheck = { &check, sizeof(check) };
	process_vm_readv(pid, &localCheck, 1, &remoteReadOnly, 1, 0);
	report("read_only", result == -EFAULT && check == 77, "%ld, value %ld",
		result, check);

	write(toChild[1], &byte, 1);
	int status = 0;
	waitpid(pid, &status, 0);
	report("child_saw_writes", WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"status %#x", status);

	// review fix round (PR #103): another user may not read root's
	// memory; root may read another user's
	int results[2];
	pipe(results);
	pid_t parent = getpid();
	fflush(stdout);
	pid_t user = fork();
	if (user == 0) {
		if (setgid(1000) != 0 || setuid(1000) != 0)
			_exit(2);
		long readResult = call(process_vm_readv(parent, &local, 1, remote, 1,
			0));
		write(results[1], &readResult, sizeof(readResult));
		char wait;
		read(toChild[0], &wait, 1);
		_exit(0);
	}
	long userResult = 1;
	read(results[0], &userResult, sizeof(userResult));
	report("other_user", userResult == -EPERM,
		"uid 1000 reading root's memory: %ld", userResult);
	long fromUser = 0;
	struct iovec localUser = { &fromUser, sizeof(fromUser) };
	result = call(process_vm_readv(user, &localUser, 1, remotePair, 1, 0));
	report("root_reads_user", result == 8, "root reading uid 1000's memory: "
		"%ld", result);
	write(toChild[1], &byte, 1);
	waitpid(user, &status, 0);

	printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
	return sFailures == 0 ? 0 : 1;
}

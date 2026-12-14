/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest regression test of the December 2026 security fixes that a
	userland program can observe without harming the kernel on a build that
	lacks them:

	 - sigaltstack() refuses an alternate stack that ends above the user
	   address space or wraps around (upstream dffa397b10). Before the fix
	   only the start was checked, so the kernel could later write a signal
	   frame across the kernel/user boundary.
	 - THREAD_SET_GS_BASE refuses a kernel address (upstream 118a0878cd) and
	   still accepts a low one (5fe869c351). The non-canonical case, which
	   faulted in the kernel before the fix, is only tried once the kernel
	   address is refused, so the old kernel is never made to fault.
	 - /dev/acpi/call refuses a caller that is not root, and its 'ACCA' ioctl
	   refuses argument pointers outside userland and too many arguments
	   (Renku #585, ff658a70c9). Before the fix, any user could open it and
	   the pointers went to ACPICA unchecked. The pointer checks are only
	   tried once the open is refused to other users, again so that the old
	   code is never handed a kernel pointer.

	Not covered here: the signal frame stack pointer check (cc201c7295; on
	the old code the test would make the kernel write into its own memory),
	the set-id debugger checks (405b14174e) and the network, app_server and
	Expander fixes, which the suites of those components exercise.

	Output format: see 3rdparty/ce/README.md.
*/


#include <OS.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>


#define SUITE "security_regress"


extern "C" status_t _kern_generic_syscall(const char* subsystem,
	uint32 function, void* buffer, size_t bufferSize);

// headers/private/system/arch/x86/arch_thread_defs.h
#define THREAD_SYSCALLS		"thread"
#define THREAD_SET_GS_BASE	1

// The highest user address on x86_64 (USER_TOP in arch_kernel.h) and an
// address inside the kernel image.
static const uint64 kUserTop = 0x7fffffdfffffULL;
static const uint64 kKernelAddress = 0xffffffff80000000ULL;
static const uint64 kNonCanonical = 0x0000800000000000ULL;


static int sFailures = 0;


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


// #pragma mark - sigaltstack


static void
test_sigaltstack()
{
	stack_t stack = {};
	stack.ss_flags = 0;

	// Starts in userland, ends past USER_TOP.
	stack.ss_sp = (void*)(addr_t)(kUserTop + 1 - 0x10000);
	stack.ss_size = 0x100000;
	int result = sigaltstack(&stack, NULL);
	int error = errno;
	report("altstack_crossing", result != 0, "sigaltstack(%p, %#zx) = %d (%s)",
		stack.ss_sp, stack.ss_size, result, result != 0 ? strerror(error) : "");

	// Wraps around the address space.
	stack.ss_sp = (void*)(addr_t)0x10000000;
	stack.ss_size = (size_t)-0x1000;
	result = sigaltstack(&stack, NULL);
	error = errno;
	report("altstack_wrap", result != 0, "sigaltstack(%p, %#zx) = %d (%s)",
		stack.ss_sp, stack.ss_size, result, result != 0 ? strerror(error) : "");

	// A real stack is still accepted.
	static char sBuffer[64 * 1024];
	stack.ss_sp = sBuffer;
	stack.ss_size = sizeof(sBuffer);
	result = sigaltstack(&stack, NULL);
	error = errno;
	report("altstack_valid", result == 0, "sigaltstack(buffer) = %d (%s)",
		result, result != 0 ? strerror(error) : "ok");

	stack.ss_flags = SS_DISABLE;
	sigaltstack(&stack, NULL);
}


// #pragma mark - GS base


static status_t
set_gs_base(uint64 base)
{
	return _kern_generic_syscall(THREAD_SYSCALLS, THREAD_SET_GS_BASE, &base,
		sizeof(base));
}


static void*
gs_base_thread(void*)
{
	// A thread of its own: the GS base is per thread, and nothing in this
	// one uses it.
	status_t status = set_gs_base(kKernelAddress);
	bool kernelRefused = status != B_OK;
	report("gs_base_kernel", kernelRefused, "kernel address: %s",
		strerror(status));

	if (kernelRefused) {
		status = set_gs_base(kNonCanonical);
		report("gs_base_noncanonical", status != B_OK,
			"non-canonical address: %s", strerror(status));
	} else {
		report("gs_base_noncanonical", false,
			"not tried: the kernel address was accepted");
	}

	status = set_gs_base(0x1000);
	report("gs_base_low", status == B_OK, "address below USER_BASE: %s",
		strerror(status));

	set_gs_base(0);
	return NULL;
}


static void
test_gs_base()
{
	pthread_t thread;
	if (pthread_create(&thread, NULL, gs_base_thread, NULL) != 0) {
		report("gs_base_kernel", false, "pthread_create failed");
		return;
	}
	pthread_join(thread, NULL);
}


// #pragma mark - /dev/acpi/call


// src/add-ons/kernel/bus_managers/acpi/Call.cpp: struct acpi_call_desc
struct acpi_call_desc {
	char*		path;
	struct {
		uint32	count;
		void*	pointer;
	}			args;
	uint32		retval;
	struct {
		size_t	length;
		void*	pointer;
	}			result;
	size_t		reslen;
};

static const char* kAcpiCall = "/dev/acpi/call";


static void
test_acpi_call()
{
	int fd = open(kAcpiCall, O_RDWR);
	if (fd < 0 && errno == ENOENT) {
		report("acpi_call_nonroot", true, "no %s on this machine", kAcpiCall);
		return;
	}
	if (fd < 0) {
		report("acpi_call_nonroot", false, "root cannot open %s: %s",
			kAcpiCall, strerror(errno));
		return;
	}
	close(fd);

	// A user other than root.
	pid_t child = fork();
	if (child == 0) {
		if (setgid(100) != 0 || setuid(1000) != 0)
			_exit(3);
		int childFD = open(kAcpiCall, O_RDWR);
		_exit(childFD < 0 ? 0 : 1);
	}
	int childStatus = 0;
	waitpid(child, &childStatus, 0);
	int exitCode = WIFEXITED(childStatus) ? WEXITSTATUS(childStatus) : -1;
	bool refused = exitCode == 0;
	report("acpi_call_nonroot", refused, "open by uid 1000: %s",
		exitCode == 0 ? "refused" : exitCode == 1 ? "allowed"
			: exitCode == 3 ? "setuid failed" : "child died");
	if (!refused) {
		report("acpi_call_kernel_args", false,
			"not tried: the device is open to every user");
		report("acpi_call_arg_count", false,
			"not tried: the device is open to every user");
		return;
	}

	fd = open(kAcpiCall, O_RDWR);
	if (fd < 0) {
		report("acpi_call_kernel_args", false, "reopen: %s", strerror(errno));
		return;
	}

	char path[] = "\\_SB_";
	char resultBuffer[64];
	acpi_call_desc desc = {};
	desc.path = path;
	desc.args.count = 1;
	desc.args.pointer = (void*)(addr_t)kKernelAddress;
	desc.result.length = sizeof(resultBuffer);
	desc.result.pointer = resultBuffer;
	int result = ioctl(fd, 'ACCA', &desc, sizeof(desc));
	int error = errno;
	report("acpi_call_kernel_args", result < 0 && error == B_BAD_ADDRESS,
		"kernel argument pointer: %d (%s)", result,
		result < 0 ? strerror(error) : "accepted");

	desc.args.count = 1000;
	desc.args.pointer = resultBuffer;
	result = ioctl(fd, 'ACCA', &desc, sizeof(desc));
	error = errno;
	report("acpi_call_arg_count", result < 0 && error == B_BAD_VALUE,
		"1000 arguments: %d (%s)", result,
		result < 0 ? strerror(error) : "accepted");

	close(fd);
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	test_sigaltstack();
	test_gs_base();
	test_acpi_call();

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

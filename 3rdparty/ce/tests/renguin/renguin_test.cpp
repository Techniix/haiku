/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test: Linux programs under Renguin (roadmap F-27), the Linux
	binary personality in the Renga kernel.

	The harness image carries Renguin's Linux test programs, built on the
	build host from 3rdparty/ce/tests/renguin/linux (see the Jamfile), and
	their expected results (linux/expected.txt: program, arguments, exit
	status, standard output). Each is copied to /tmp, started like any
	program (the kernel's personality hook hands it to the renguin module,
	which loads it and answers its Linux system calls), and must give
	exactly the expected exit status and output:

	  module                   the renguin personality module is installed
	  boot_free                (batch 14) /boot has at least 128 MiB free
	                           (the Linux roots take room)
	  native_after             a native program still runs normally after
	                           the Linux ones (the hook leaves native teams
	                           alone)
	  <program>                the program's exit status and output match

	The programs: hello (write and exit_group, nothing else), ebadf and
	enosys (Linux errno numbers), exit, xmm (vector registers kept across a
	system call), args (the initial stack), mem (mmap, munmap, mprotect,
	brk), fileio, ids, proc (fork, vfork, clone, execve, wait4), threads
	(clone threads, futexes), signals (Linux signal frames, rt_sigreturn),
	and static glibc programs: libc, libc-pie (static PIE), pthread,
	libc-signals, libc-fs, libc-procfs.

	Then dynamic Linux programs from the harness image's Linux root
	(/boot/system/non-packaged/compat/linux: Alpine's minirootfs with GNU
	coreutils and the dyn/ test programs, see root/build-root.sh), each run
	by its Haiku path from a native shell and compared with its expected
	output and exit status:

	  root.present             the Linux root and its loaders are there
	  dyn.hello_musl/glibc     a dynamic program through ld-musl/ld-linux
	  dyn.busybox              busybox's shell: arithmetic, the root's files
	  dyn.busybox_applets      a pipeline of applets, files in Haiku's /tmp
	  dyn.coreutils            GNU coreutils (ls, sort, head, sha256sum)
	  dyn.net_musl/glibc       sockets, SCM_RIGHTS, getaddrinfo, netlink
	                           (getifaddrs, if_nameindex, RTM_GETROUTE)
	  brand.native_ifunc       Chromium R-8: a native clang/ld.lld program
	                           with an IFUNC and EI_OSABI 3 runs natively
	  brand.native_gnu         a native program with EI_OSABI 3 runs
	                           natively
	  brand.static_linux       static glibc programs (IFUNCs, EI_OSABI 3)
	                           stay Linux programs
	  brand.debugger_fault     a debugger on a Linux team gets its fault
	  ia32.native_int80        (batch 17, roadmap R13a) int 0x80 from a
	                           native program faults (handler told the
	                           instruction), no Haiku call is made
	  ia32.native_syscall32    SYSCALL from the 32-bit user code segment
	                           faults; the handler runs as 64-bit code and
	                           its return resumes the 32-bit code (on the
	                           old kernel, IA32_MSR_CSTAR 0: a kernel crash)
	  ia32.native_sigreturn_cs a signal context naming the kernel's code
	                           and data segments returns to user mode (the
	                           old kernel's IRET went to ring 0)
	  ia32.native_sigreturn_rip, _mxcsr, _xstate
	                           a context with a non-canonical instruction
	                           pointer ends in SIGSEGV; bad MXCSR bits and
	                           XSAVE header are made safe (each a kernel
	                           panic before)
	  ia32.native_debugger_state  the same values set by a debugger
	  ia32.syscall32_path      which path libc-ia32's SYSCALL probes took
	  ia32.native_segments     (batch 18, R13b PR 4) native threads keep
	                           %fs, %gs and their TLS block through many
	                           switches with an i386 program that keeps
	                           loading its own GDT TLS entries
	                           (i386-tls spin) on the same CPUs
	  x87.signal_initial_cw    (fix/x87-initial-cw) x87 put back into its
	                           initial state after a saved control word of
	                           0x027F: a signal handler's return gives
	                           0x037F, not the stale 0x027F
	  x87.debugger_initial_cw  the same through a debugger's get/set
	  fpu_signal.<how>_<when>  (fix/native-signal-fpu) the x87 control
	                           word and MXCSR after a signal handler: kept
	                           (keep), not the handler's live ones (live),
	                           the context's edited ones (edit); delivered
	                           at a blocking read()'s return with
	                           SA_RESTART (restart), without (eintr), and
	                           by an interrupt (async). The handler's
	                           context must show the program's values;
	                           syscall_keep: kept across getuid() and a
	                           blocking read() without a signal;
	                           exec_initial: exec starts the program with
	                           the initial ones; first_entry_signal,
	                           thread_inherit, fork_inherit: a new thread
	                           (also one signalled before it first runs)
	                           and a fork child start with the creator's
	  linux_command            the linux command's clean environment: the
	                           Linux PATH, apk found, Wayland variables
	  dyn.apk_update           apk update from a local repository on a
	                           dual-stack name (IPv6 unreachable first),
	                           well inside libfetch's 60 s timeout
	  dyn.udev_musl            (batch 17, R8) the root's libudev-zero on
	                           Renguin's /sys and uevents: a uinput pad's
	                           "add" on the udev monitor with
	                           ID_INPUT_JOYSTICK, udev_enumerate finds it
	                           and its parent's name, lookup by device
	                           number, its "remove"
	  dyn.sys_musl/glibc       connect() to an unreachable IPv6 address
	                           fails and polls writable, UDP connect()
	                           there fails ENETUNREACH (apk), SIGINT
	                           interrupts blocked calls, posix_fallocate on a sealed memfd
	                           (weston's buffers), FALLOC_FL_KEEP_SIZE,
	                           Linux pseudo-terminals and forkpty()
	  dyn.fds_musl/glibc       epoll, eventfd, timerfd, signalfd, inotify,
	                           memfd with sealing, on Renga's own
	  dyn.wget                 busybox wget from a busybox nc server on
	                           localhost (/etc/hosts), Renguin's sockets
	  chrome.dump_dom          only in images with the Chromium layer
	                           (ce-test.py --linux-chromium): Alpine's
	                           Chromium, headless, loads a local page, runs
	                           its script and prints the DOM (in
	                           --single-process, an unsupported mode
	                           that crashes at shutdown also on Linux,
	                           a SIGSEGV/SIGBUS after the dump passes);
	                           chrome.dump_dom_multi: the same with
	                           Chromium's process model, five runs;
	                           chrome.window_multi (batch 12): plain
	                           "chromium" (Alpine's launcher and
	                           renguin.conf) in a window on Renga's
	                           compositor, its renderer runs the page
	                           and it is still running after 90 s
	  chrome.sandbox_*         (batch 17, R6) Chromium's sandbox, both
	                           layers: chrome://sandbox, a renderer's
	                           forbidden call gets SIGSYS
	                           (run_chromium_sandbox())
	  chrome.usable_*          (batch 16) Chromium usable in a window:
	                           zygote, renderer and GPU processes, the
	                           page's script, the window size, video,
	                           downloads to ~/Downloads, a clean quit
	                           (run_chromium_usable())
	  libc-ipc ... libc-xattr  (batch 10, static glibc programs in
	                           linux/expected.txt) POSIX timers and System
	                           V IPC, abstract AF_UNIX names, the vDSO,
	                           shared futexes between processes, gamepads
	                           through evdev and uinput, extended
	                           attributes on Haiku attributes;
	                           libc-sysfs (batch 17, R8): /sys's tree,
	                           a uinput pad's entries and links, its
	                           uevents in the kernel's and udevd's formats;
	                           libc-dualstack (batch 11): IPv4-mapped IPv6
	                           (an AF_INET6 socket to ::ffff:127.0.0.1)
	  xattr.native             what libc-xattr wrote is a BFS attribute
	                           with the right type, seen by listattr
	  dyn.ip                   busybox ip addr/route (netlink) and ifconfig
	                           (SIOCGIF* ioctls) show the loopback "lo"
	  dyn.resolv_conf          /etc/resolv.conf in the root is Haiku's own
	  debian.*                 (batch 14) the Debian root beside the Alpine
	                           one, through chroot(): glibc 2.41, ldconfig,
	                           libstdc++, an SDL2 game, GLES on llvmpipe
	                           (see run_debian_checks())
	  debian.i386_*            (batch 18, R14) the same root's i386 side
	                           (multiarch: libc6:i386 beside libc6):
	                           glibc and libstdc++, SDL2, the shared
	                           ld.so.cache (see run_debian_i386_checks())
	  i386.dynamic             (batch 18, R13b PR 5) a dynamically linked
	                           i386 glibc program in the Debian root's
	                           i386 side (R14; Debian's libc6:i386),
	                           through chroot():
	                           ld-linux.so.2, TLS in two threads, the i386
	                           auxiliary vector, the 32-bit vDSO and
	                           __kernel_vsyscall, dlopen() of libm and of
	                           a library with TLS of its own
	                           (run_debian_i386_checks())
	  i386.aslr                (batch 18) six runs of it: program,
	                           interpreter, vDSO, stack and mmap() bases
	                           each differ between runs, below 0xffffe000,
	                           without overlaps
	  wine.*                   (batch 18, R16 PR 4) Wine from the Debian
	                           root's optional Wine layer (ce-test.py
	                           --wine, renga-* images): wine.prefix,
	                           wine.cmd (64-bit and syswow64 cmd.exe),
	                           wine.win16_refused, wine.window through
	                           Xwayland (see run_wine_checks())

	Programs listed in kPending are reported as CE-INFO lines with their
	result, not as checks, until they pass (each with the reason, recorded
	in the roadmap's F-27 entry); everything else has to pass.

	Output format: see 3rdparty/ce/README.md.
*/


#include <FindDirectory.h>
#include <fs_info.h>
#include <fs_volume.h>
#include <OS.h>
#include <Path.h>
#include <debugger.h>
#include <image.h>

#include <Application.h>
#include <WindowInfo.h>

#include <errno.h>
#include <fcntl.h>
#include <fenv.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

extern char** environ;


#define SUITE "renguin"

static const char* kSource = "/boot/system/non-packaged/data/renguin-tests";
static const char* kWork = "/tmp/renguin-tests";

static const char* kModule
	= "/boot/system/add-ons/kernel/personalities/renguin";

// Programs that do not pass yet; see the roadmap's F-27 entry. (libc-fs
// was here until its utimensat check accepted Renguin's noatime-style
// access times on BFS, 2026-11-14.)
// (i386.pthread was here until R16 PR 1 gave i386 programs
// set_robust_list().)
static const char* kPending[] = { NULL };

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[700];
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


//! fix/xdg-runtime-private: the user's runtime directory
static std::string
runtime_dir()
{
	const char* runtime = getenv("XDG_RUNTIME_DIR");
	if (runtime != NULL && runtime[0] != '\0')
		return runtime;
	char path[64];
	snprintf(path, sizeof(path), "/boot/system/var/run/user/%d",
		(int)getuid());
	return path;
}


static std::string
run(const std::string& command)
{
	std::string output;
	FILE* pipe = popen(command.c_str(), "r");
	if (pipe == NULL)
		return output;
	char buffer[4096];
	size_t bytes;
	while ((bytes = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
		output.append(buffer, bytes);
	pclose(pipe);
	return output;
}


//! expected.txt writes line breaks as \n, as printf %b reads them
static std::string
unescape(const std::string& text)
{
	std::string result;
	for (size_t i = 0; i < text.size(); i++) {
		if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == 'n') {
			result += '\n';
			i++;
		} else
			result += text[i];
	}
	return result;
}


static std::string
one_line(std::string text)
{
	for (size_t i = 0; i < text.size(); i++) {
		if (text[i] == '\n')
			text[i] = '|';
	}
	if (text.size() > 240)
		text.resize(240);
	return text;
}


static bool
is_pending(const std::string& program)
{
	for (int i = 0; kPending[i] != NULL; i++) {
		if (program == kPending[i])
			return true;
	}
	return false;
}


static const char* kRoot = "/boot/system/non-packaged/compat/linux";
// batch 14: the Debian root beside it (root/build-debian-root.sh)
static const char* kDebianRoot
	= "/boot/system/non-packaged/compat/linux-roots/debian";
// only Renga images (HAIKU_RENGA_IMAGE, 3rdparty/ce/Jamfile) have it; their
// Debian root has the gl layer
static const char* kRengaImageMarker
	= "/boot/system/settings/package-repositories/Renga";


struct RootCheck {
	const char*	name;
	const char*	command;	// run by a native sh; $R is the Linux root
	int			status;
	const char*	output;		// exact, trailing line breaks dropped
};

#define BB "$R/bin/busybox"

static const RootCheck kRootChecks[] = {
	{ "dyn.hello_musl", "RENGUIN_TEST_ENV=1 $R/opt/renguin-tests/hello-musl x", 0,
		"hello dynamic argc=2 arg=x tls=7 env=yes" },
	{ "dyn.hello_glibc", "RENGUIN_TEST_ENV=1 $R/opt/renguin-tests/hello-glibc x", 0,
		"hello dynamic argc=2 arg=x tls=7 env=yes" },
	{ "dyn.busybox", BB " sh -c 'echo $((6 * 7)); cat /etc/alpine-release'",
		0, "42\n3.24.4" },
	{ "dyn.busybox_applets", BB " sh -c 'rm -rf /tmp/rg-bb && mkdir -p "
		"/tmp/rg-bb && cd /tmp/rg-bb && printf \"b\\na\\nc\\n\" > f && "
		"cp f g && sort g | head -n 2 | tr \"\\n\" \" \" && wc -l < f "
		"&& cd / && rm -r /tmp/rg-bb && test ! -e /tmp/rg-bb && echo gone'",
		0, "a b 3\ngone" },
	{ "dyn.coreutils", BB " sh -c '/bin/ls /opt/renguin-tests | /usr/bin/sort "
		"| /usr/bin/head -n 1; printf \"x\\n\" | /usr/bin/sha256sum; "
		"/bin/ls --version | /usr/bin/head -n 1'", 0,
		"fds-glibc\n73cb3858a687a8494ca3323053016282f3dad39d42cf62ca4e79dda2"
		"aac7d9ac  -\nls (GNU coreutils) 9.11" },
	{ "dyn.net_musl", "$R/opt/renguin-tests/net-musl", 0,
		"tcp4 ok\ntcp6 ok\nudp4 ok\nunix ok\nsocketpair ok\nfdpass ok\nfdpass_socket ok\n"
		"timeouts ok\nnonblock ok\ngai ok\nifaddrs ok\nifindex ok\n"
		"route ok\nok" },
	{ "dyn.net_glibc", "$R/opt/renguin-tests/net-glibc", 0,
		"tcp4 ok\ntcp6 ok\nudp4 ok\nunix ok\nsocketpair ok\nfdpass ok\nfdpass_socket ok\n"
		"timeouts ok\nnonblock ok\ngai ok\nifaddrs ok\nifindex ok\n"
		"route ok\nok" },
	{ "dyn.fds_musl", "$R/opt/renguin-tests/fds-musl", 0,
		"epoll ok\neventfd ok\ntimerfd ok\nsignalfd ok\ninotify ok\n"
		"memfd ok\nok" },
	{ "dyn.fds_glibc", "$R/opt/renguin-tests/fds-glibc", 0,
		"epoll ok\neventfd ok\ntimerfd ok\nsignalfd ok\ninotify ok\n"
		"memfd ok\nok" },
	// the linux command (src/bin/linux): a clean Linux environment, so
	// Linux tools are found before Haiku's (hardware: apk, ip "not found"
	// from busybox sh started with Haiku's PATH)
	{ "linux_command", "/bin/linux sh -c 'echo $PATH; command -v apk; "
		"echo $XDG_RUNTIME_DIR $WAYLAND_DISPLAY; "
		"echo $DBUS_SYSTEM_BUS_ADDRESS'", 0,
		"/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin\n"
		"/sbin/apk\n/boot/system/var/run/user/0 wayland-0\n"
		"unix:path=/boot/system/var/run/user/0/bus" },
		// (fix/xdg-runtime-private: the user's own runtime directory, out
		// of the shared /tmp; the harness runs as Haiku's uid 0)
	// the linux command's locale (batch 3): Linux programs said
	// "Translation: Unsupported language 'C.UTF-8'" on hardware. C,
	// POSIX and C.UTF-8 become English; Haiku's language-only names and
	// its @strings=messages modifier become what Linux C libraries know.
	{ "linux_locale_default", "unset LC_ALL LC_MESSAGES LC_NUMERIC LC_TIME "
		"LC_MONETARY; LANG=C.UTF-8 /bin/linux sh -c 'echo $LANG'", 0,
		"en_US.UTF-8" },
	{ "linux_locale_haiku_names", "unset LC_ALL LANG LC_NUMERIC "
		"LC_MONETARY; LC_MESSAGES=de.UTF-8 "
		"LC_TIME=en_GB.UTF-8@strings=messages /bin/linux sh -c "
		"'echo $LANG $LC_TIME'", 0, "de_DE.UTF-8 en_GB.UTF-8" },
	{ "linux_locale_kept", "unset LC_ALL LC_MESSAGES; LANG=pt_BR.UTF-8 "
		"/bin/linux sh -c 'echo $LANG'", 0, "pt_BR.UTF-8" },
	// apk update from a repository on a dual-stack name whose IPv6
	// address has no route (renga-dual.test, root/build-root.sh): apk must
	// fall back to IPv4 (it hung on hardware with dl-cdn.alpinelinux.org)
	{ "dyn.apk_update", BB " nc -l -p 8089 -s 127.0.0.1 < "
		"$R/opt/renguin-data/apk-response > /dev/null &\nserver=$!\n"
		"sleep 2\nstart=$(date +%s)\n"
		"/bin/linux timeout 60 apk --allow-untrusted --no-cache "
		"--repositories-file /dev/null --repository "
		"http://renga-dual.test:8089/repo update > /tmp/rg-apk.log 2>&1\n"
		"status=$?\nelapsed=$(($(date +%s) - start))\n"
		"kill $server 2>/dev/null\nwait $server 2>/dev/null\n"
		"echo rc=$status\n[ $status = 0 ] || cat /tmp/rg-apk.log\n"
		"[ $elapsed -lt 15 ] && echo fast || echo \"slow: ${elapsed} s\"\n"
		"rm -f /tmp/rg-apk.log", 0, "rc=0\nfast" },
	{ "dyn.sys_musl", "$R/opt/renguin-tests/sys-musl", 0,
		"connect6_nonblock ok\nconnect6_failed_poll ok\nudp6_route ok\n"
		"connect6_block ok\nconnect_fallback ok\n"
		"connect_nonblock_poll ok\n"
		"sigint_read ok\nsigint_poll ok\nmemfd_fallocate ok\n"
		"fallocate_keep ok\nmemfd_shared ok\npty ok\nforkpty ok\npty_ctrl_c ok\n"
		"termios2 ok\nok" },
	{ "dyn.sys_glibc", "$R/opt/renguin-tests/sys-glibc", 0,
		"connect6_nonblock ok\nconnect6_failed_poll ok\nudp6_route ok\n"
		"connect6_block ok\nconnect_fallback ok\n"
		"connect_nonblock_poll ok\n"
		"sigint_read ok\nsigint_poll ok\nmemfd_fallocate ok\n"
		"fallocate_keep ok\nmemfd_shared ok\npty ok\nforkpty ok\npty_ctrl_c ok\n"
		"termios2 ok\nok" },
	// batch 17 (R8): libudev-zero (dyn-udev/udev-check.c, musl only)
	{ "dyn.udev_musl", "$R/opt/renguin-tests/udev-check-musl", 0,
		"load\nmonitor_add\nenumerate\ndevnum\nmonitor_remove\nok" },
	// Alpine's busybox has no httpd: busybox nc answers one request with a
	// canned HTTP response (a Linux TCP server, on 127.0.0.1: Haiku's IPv6
	// has no IPv4-mapped addresses, so nc's default [::] listener would
	// see no IPv4 client), busybox wget fetches it (a Linux TCP client, by
	// address: localhost resolves to ::1 first, as on Linux; getaddrinfo()
	// is checked by the net programs).
	{ "dyn.wget", "printf 'HTTP/1.0 200 OK\\r\\nContent-Length: 12\\r\\n"
		"Content-Type: text/plain\\r\\n\\r\\nrenguin-www\\n' > /tmp/rg-response"
		"\n" BB " nc -l -p 8088 -s 127.0.0.1 < /tmp/rg-response > /dev/null &"
		"\nserver=$!\nsleep 2\n" BB " wget -q -T 20 -O - "
		"http://127.0.0.1:8088/index.html\nstatus=$?\nkill $server "
		"2>/dev/null\nwait $server 2>/dev/null\nrm -f /tmp/rg-response\n"
		"exit $status", 0, "renguin-www" },
	// batch 16 (review of PR 61): libc-caps as root (RENGUIN_ROOT=1): all
	// capabilities, and a drop is remembered (capget() reports none after
	// dropping everything; Chromium's DropAllCapabilities() CHECKs that)
	{ "libc-caps_root", "RENGUIN_ROOT=1 /tmp/renguin-tests/libc-caps", 0,
		"version\nget\ndrop\nraise\nother\nfork\nok" },
	{ "dyn.ip", BB " sh -c 'ip -o addr show lo | grep -c \"inet 127.0.0.1/8\"; "
		"ip route | grep -c \" dev \" | grep -qv \"^0$\" && echo routes; "
		"ifconfig lo | grep -c \"127.0.0.1\"'", 0, "1\nroutes\n1" },
	{ NULL, NULL, 0, NULL }
};


/*!	Runs one RootCheck in its own native shell: $R is the Linux root, $D
	the Debian root (batch 14; amd64 and i386 since batch 18, R14). The
	command runs in its own shell so that its jobs and quoting stay its
	own; single quotes in it are passed through a file.
*/
static void
run_root_check(const RootCheck& check, int index)
{
	std::string script = std::string("/tmp/renguin-check-")
		+ std::to_string(index) + ".sh";
	FILE* file = fopen(script.c_str(), "w");
	if (file == NULL) {
		report(check.name, false, "cannot write %s", script.c_str());
		return;
	}
	fprintf(file, "R=%s\nD=%s\n%s\n", kRoot, kDebianRoot, check.command);
	fclose(file);
	std::string command = "cd /tmp && { timeout 90 /bin/sh " + script
		+ " 2>/tmp/renguin-check.err; printf '\\nCE-RC:%d\\n' $?; }";

	bigtime_t started = system_time();
	std::string output = run(command);
	bigtime_t took = system_time() - started;
	unlink(script.c_str());
	size_t marker = output.rfind("\nCE-RC:");
	int status = -1;
	std::string got;
	if (marker != std::string::npos) {
		status = atoi(output.c_str() + marker + 7);
		got = output.substr(0, marker);
		while (!got.empty() && got.back() == '\n')
			got.pop_back();
	}
	std::string want = check.output;
	bool pass = status == check.status && got == want;
	std::string errors;
	if (!pass) {
		errors = run("head -c 300 /tmp/renguin-check.err");
	}
	report(check.name, pass,
		"exit %d (want %d), %.0f ms, output [%s]%s%s%s%s%s", status,
		check.status, took / 1000.0, one_line(got).c_str(),
		pass ? "" : " (want [", pass ? "" : one_line(want).c_str(),
		pass ? "" : "])", errors.empty() ? "" : " stderr: ",
		one_line(errors).c_str());
}


static void
run_root_checks()
{
	std::string loader = std::string(kRoot) + "/lib/ld-musl-x86_64.so.1";
	std::string glibcLoader = std::string(kRoot) + "/lib64/ld-linux-x86-64.so.2";
	bool present = access(loader.c_str(), F_OK) == 0
		&& access(glibcLoader.c_str(), F_OK) == 0;
	report("root.present", present, "%s: %s", kRoot,
		present ? "ld-musl and ld-linux present" : "missing");
	if (!present)
		return;

	for (int i = 0; kRootChecks[i].name != NULL; i++)
		run_root_check(kRootChecks[i], i);

	// Name servers: the root's /etc/resolv.conf is Haiku's own file.
	const char* haikuResolv = "/boot/system/settings/network/resolv.conf";
	if (access(haikuResolv, F_OK) == 0) {
		std::string haiku = run(std::string("cat ") + haikuResolv);
		std::string linux = run(std::string(kRoot)
			+ "/bin/busybox cat /etc/resolv.conf 2>&1");
		report("dyn.resolv_conf", !haiku.empty() && haiku == linux,
			"Linux view %zu bytes, Haiku's %zu bytes", linux.size(),
			haiku.size());
	} else {
		printf("CE-INFO renguin: no %s on this machine (no DHCP name "
			"server); dyn.resolv_conf not checked\n", haikuResolv);
	}
}


/*!	Batch 14, Steam groundwork (roadmap F-27; docs/design/flatpak-and-
	steam-under-renguin.md, "Steam", items 2 and 3, 64-bit only): the
	Debian 13 root beside the Alpine one (root/build-debian-root.sh), its
	programs started through Renguin's chroot() (Alpine's busybox chroot),
	outside any Steam client. The test programs are built against the
	root's own glibc 2.41, libstdc++ and SDL2 (debian/).
	  debian.present          the root, its loader and test programs
	  debian.dash             Debian's /bin/sh, the root's own files
	  debian.glibc_no_cache   glibc-check without /etc/ld.so.cache: the
	                          loader's multiarch search, rseq (or its clean
	                          absence), pthreads over clone3 or clone,
	                          dlopen, NSS passwd and hosts, os-release
	  debian.ldconfig         Debian's ldconfig writes the cache, and
	                          ldconfig -p reads it (SDL2 listed)
	  debian.ld_so_cache_used the loader finds libm and libSDL2 in the cache
	                          without a path search (LD_DEBUG=libs), and
	                          does search the paths with an empty cache
	  debian.cxx              libstdc++: exceptions, std::thread, iostream
	  debian.sdl_game         a small SDL2 game, headless (SDL's dummy video
	                          and audio): 120 frames with keyboard events,
	                          software rendering read back, timer, threads,
	                          the audio callback thread, SDL_GetBasePath()
	  debian.sdl_gamepad      (batch 17, R9) SDL2 with Debian's libudev1
	                          uses udev for pads: a uinput pad made after
	                          SDL_Init() is added through the udev monitor,
	                          opened, a button press arrives, its removal
	  debian.gl_llvmpipe      renga-* images (the root's gl layer): EGL
	                          surfaceless, GLES2 on Mesa's llvmpipe, a
	                          cleared framebuffer and a shaded triangle
	                          read back (LLVM's JIT under Renguin)
	The windowed SDL game is wayland_test's linux_sdl_window.
*/
#define DC BB " chroot $D"

static const RootCheck kDebianChecks[] = {
	{ "debian.dash", DC " /bin/sh -c 'echo $((6 * 7)); read v < "
		"/etc/debian_version; echo ${v%%.*}'", 0, "42\n13" },
	{ "debian.glibc_no_cache", "rm -f $D/etc/ld.so.cache\n"
		DC " /opt/renguin-tests/glibc-check", 0,
		"glibc_2.41 ok\nrseq ok\nthreads ok\ndlopen ok\ndlopen_sdl2 ok\n"
		"nss_passwd ok\nnss_hosts ok\nos_release ok\nok" },
	{ "debian.ldconfig", DC " /sbin/ldconfig || exit 1\n"
		"[ -s $D/etc/ld.so.cache ] && echo cache\n"
		DC " /sbin/ldconfig -p > /tmp/rg-ldconfig.txt\n"
		BB " head -n 1 /tmp/rg-ldconfig.txt | " BB " grep -o "
		"\"libs found in cache .*\"\n"
		BB " grep -c \"libSDL2-2.0.so.0 (libc6,x86-64)\" /tmp/rg-ldconfig.txt\n"
		"rm -f /tmp/rg-ldconfig.txt", 0,
		"cache\nlibs found in cache `/etc/ld.so.cache'\n1" },
	// glibc prints "search cache=" before it reads the cache, so that line
	// alone proves nothing: for libm and libSDL2 (both dlopen()ed) the
	// cache line must be followed directly by "trying file=", and no
	// "search path=" may come for them. Then the same with an empty cache
	// must show the path search (the check's own negative control), and
	// ldconfig makes the cache again.
	{ "debian.ld_so_cache_used", "cat > /tmp/rg-cache.awk << 'EOF'\n"
		"/find library=/ { lib = $0; sub(/.*find library=/, \"\", lib); "
		"sub(/ .*/, \"\", lib); state = 0; next }\n"
		"lib != \"libm.so.6\" && lib != \"libSDL2-2.0.so.0\" { next }\n"
		"/search cache=\\/etc\\/ld.so.cache/ { state = 1; next }\n"
		"state == 1 && /trying file=/ { hit[lib] = 1 }\n"
		"{ state = 0 }\n"
		"/search path=/ { miss[lib] = 1 }\n"
		"END { if (hit[\"libm.so.6\"] && hit[\"libSDL2-2.0.so.0\"] && "
		"!miss[\"libm.so.6\"] && !miss[\"libSDL2-2.0.so.0\"]) "
		"print \"cache-used\"; else print \"cache-not-used\" }\n"
		"EOF\n"
		"LD_DEBUG=libs " DC " /opt/renguin-tests/glibc-check "
		"2> /tmp/rg-lddebug.txt | " BB " tail -n 1\n"
		BB " awk -f /tmp/rg-cache.awk /tmp/rg-lddebug.txt\n"
		": > $D/etc/ld.so.cache\n"
		"LD_DEBUG=libs " DC " /opt/renguin-tests/glibc-check "
		"2> /tmp/rg-lddebug.txt | " BB " tail -n 1\n"
		BB " awk -f /tmp/rg-cache.awk /tmp/rg-lddebug.txt\n"
		DC " /sbin/ldconfig\nrm -f /tmp/rg-lddebug.txt /tmp/rg-cache.awk",
		0, "ok\ncache-used\nok\ncache-not-used" },
	{ "debian.cxx", DC " /opt/renguin-tests/cxx-check", 0,
		"static_init ok\nexceptions ok\nthreads ok\niostream ok\nok" },
	{ "debian.sdl_game", DC " /opt/renguin-tests/sdl-game headless", 0,
		"platform ok\nbasepath ok\nvideo ok\nrender ok\nevents ok\ntimer ok\n"
		"thread ok\naudio ok\nok" },
	// batch 17 (R9): SDL2 finds a pad through udev (libudev1 on Renguin's
	// /sys and uevents), hot-plugged after SDL_Init()
	{ "debian.sdl_gamepad", DC " /opt/renguin-tests/sdl-gamepad", 0,
		"udev\nhotplug_add\nbuttons\npress\nhotplug_remove\nok" },
	{ NULL, NULL, 0, NULL }
};

/*!	batch 17 (R7): ptrace() through real debuggers, from the Debian root's
	debug layer (renga-* images): gdb and strace on Renguin.
	  ladder.gdb     gdb sets a breakpoint in a test program (debian/
	                 gdb-target.c), runs it to there, steps a line
	                 (single steps), prints a local (PEEK of the stack),
	                 backtraces through main, and continues to the end
	  ladder.strace  strace -f follows a test program (debian/
	                 strace-target.c): its write(), getppid() and close()
	                 calls with arguments and results, and its exit status
*/
static const RootCheck kDebianDebugChecks[] = {
	{ "ladder.gdb", DC " /usr/bin/gdb -batch -nx "
		"-ex 'set startup-with-shell off' "
		"-ex 'set disable-randomization off' -ex 'break add' -ex run "
		"-ex next -ex 'print sum' -ex bt -ex continue "
		"/opt/renguin-tests/gdb-target > /tmp/rg-gdb.txt 2>&1\n"
		BB " grep -c \"^Breakpoint 1, add (a=2, b=3) at\" /tmp/rg-gdb.txt\n"
		BB " grep -c \"^\\$1 = 5\" /tmp/rg-gdb.txt\n"
		BB " grep -c \"^#1 .* main () at\" /tmp/rg-gdb.txt\n"
		BB " grep -c \"^total 5\" /tmp/rg-gdb.txt\n"
		BB " grep -c \"exited normally\" /tmp/rg-gdb.txt\n"
		BB " tail -n 12 /tmp/rg-gdb.txt >&2\n"
		"rm -f /tmp/rg-gdb.txt", 0, "1\n1\n1\n1\n1" },
	{ "ladder.strace", DC " /usr/bin/strace -f -qq "
		"-e trace=write,getppid,close /opt/renguin-tests/strace-target "
		"> /tmp/rg-strace.out 2> /tmp/rg-strace.txt\n"
		"echo rc=$?\n"
		BB " grep -c '^write(1, \"strace-target\\\\n\", 14) *= 14$' "
		"/tmp/rg-strace.txt\n"
		BB " grep -c '^getppid() *= [0-9][0-9]*$' /tmp/rg-strace.txt\n"
		BB " grep -c '^close(-1) *= -1 EBADF' /tmp/rg-strace.txt\n"
		"cat /tmp/rg-strace.out\n"
		"cat /tmp/rg-strace.txt >&2\n"
		"rm -f /tmp/rg-strace.txt /tmp/rg-strace.out", 0,
		"rc=4\n1\n1\n1\nstrace-target" },
	{ NULL, NULL, 0, NULL }
};

static const RootCheck kDebianGlCheck = { "debian.gl_llvmpipe",
	"LIBGL_ALWAYS_SOFTWARE=1 " DC " /opt/renguin-tests/gl-check", 0,
	"egl ok\ncontext ok\nllvmpipe ok\nclear ok\ntriangle ok\nok" };


static void
run_debian_checks()
{
	std::string loader = std::string(kDebianRoot)
		+ "/usr/lib64/ld-linux-x86-64.so.2";
	std::string tests = std::string(kDebianRoot) + "/opt/renguin-tests";
	// every x86_64 harness image has the Debian root: missing is a failure
	bool present = access(loader.c_str(), F_OK) == 0
		&& access((tests + "/glibc-check").c_str(), X_OK) == 0
		&& access((std::string(kRoot) + "/bin/busybox").c_str(), X_OK) == 0;
	report("debian.present", present, "%s: %s", kDebianRoot,
		present ? "ld-linux, test programs and busybox's chroot present"
			: "missing");
	if (!present)
		return;

	int index = 100;
	for (int i = 0; kDebianChecks[i].name != NULL; i++)
		run_root_check(kDebianChecks[i], index++);
	bool rengaImage = access(kRengaImageMarker, F_OK) == 0;
	if (access((tests + "/gl-check").c_str(), X_OK) == 0)
		run_root_check(kDebianGlCheck, index++);
	else if (rengaImage) {
		report(kDebianGlCheck.name, false, "a Renga image without the "
			"Debian root's gl layer (no %s/gl-check)", tests.c_str());
	} else {
		printf("CE-INFO renguin: a minimum image: the Debian root has no gl "
			"layer (renga-* images only); debian.gl_llvmpipe not checked\n");
		fflush(stdout);
	}
	// batch 17 (R7): gdb and strace, the debug layer
	if (access((std::string(kDebianRoot) + "/usr/bin/gdb").c_str(), X_OK)
			== 0) {
		for (int i = 0; kDebianDebugChecks[i].name != NULL; i++)
			run_root_check(kDebianDebugChecks[i], index++);
	} else if (rengaImage) {
		for (int i = 0; kDebianDebugChecks[i].name != NULL; i++) {
			report(kDebianDebugChecks[i].name, false, "a Renga image "
				"without the Debian root's debug layer (no gdb)");
		}
	} else {
		printf("CE-INFO renguin: a minimum image: the Debian root has no "
			"debug layer (renga-* images only); ladder.gdb and "
			"ladder.strace not checked\n");
		fflush(stdout);
	}
}


/*!	batch 18 (R14): the Debian root is a multiarch one, amd64 and i386
	side by side as a Steam host has it (root/build-debian-root.sh, layers
	base-i386 and dev-i386): one /etc/ld.so.cache for both, written by the
	root's own (amd64) ldconfig. The i386 programs (debian/i386/) are in
	/opt/renguin-tests/i386 and run through busybox's chroot like the
	amd64 ones (a 64-bit Linux program executes them, as on a multilib
	system). run_debian_checks() runs first: its debian.ldconfig and
	debian.ld_so_cache_used leave a cache the root's ldconfig wrote.
	  debian.i386_hello        a dynamic i386 glibc and libstdc++ program:
	                           32-bit pointers, AT_PLATFORM "i686", an
	                           exception through 20 frames, std::thread
	                           with a mutex and a condition variable
	  debian.i386_sdl          the i386 build of debian/sdl-game.c,
	                           headless (the mirror of debian.sdl_game):
	                           SDL2 i386 with its dummy video and audio
	  debian.ld_so_cache_i386  ldconfig -p lists libc.so.6 and
	                           libSDL2-2.0.so.0 as "libc6" (i386, from
	                           /usr/lib/i386-linux-gnu) beside the
	                           "libc6,x86-64" ones; ld-linux.so.2 finds
	                           libm and libSDL2 through the cache without
	                           a path search (LD_DEBUG=libs), and does
	                           search the paths with an empty cache
	  i386.dynamic, i386.aslr  (R13b PR 5, i386 ASLR) in their new place
*/
static const RootCheck kDebianI386Checks[] = {
	{ "debian.i386_hello", DC " /opt/renguin-tests/i386/hello", 0,
		"ilp32 ok\nplatform ok\nexceptions ok\nthreads ok\nok" },
	{ "debian.i386_sdl", DC " /opt/renguin-tests/i386/sdl-game headless", 0,
		"platform ok\nbasepath ok\nvideo ok\nrender ok\nevents ok\ntimer ok\n"
		"thread ok\naudio ok\nok" },
	// the cache's i386 entries are tagged "libc6" (no ",x86-64"), and
	// point into the i386 multiarch directory; then as
	// debian.ld_so_cache_used, for the i386 loader: a "search cache" line
	// directly followed by "trying file=" in i386-linux-gnu, no
	// "search path=" for libm and libSDL2; with an empty cache the path
	// search (negative control); ldconfig makes the cache again
	{ "debian.ld_so_cache_i386", DC " /sbin/ldconfig || exit 1\n"
		DC " /sbin/ldconfig -p > /tmp/rg-ldconfig.txt\n"
		"a='(, OS ABI: [^)]*)?\\) => '\n"
		"for l in \"libc\\.so\\.6 \\(libc6$a/.*/i386-linux-gnu/libc\\.so\\.6\\$\" "
		"\"libSDL2-2\\.0\\.so\\.0 \\(libc6$a/.*/i386-linux-gnu/\" "
		"\"libc\\.so\\.6 \\(libc6,x86-64$a/.*/x86_64-linux-gnu/\" "
		"\"libSDL2-2\\.0\\.so\\.0 \\(libc6,x86-64$a/.*/x86_64-linux-gnu/\"; "
		"do " BB " grep -c -E \"$l\" /tmp/rg-ldconfig.txt; done\n"
		"cat > /tmp/rg-cache.awk << 'EOF'\n"
		"/find library=/ { lib = $0; sub(/.*find library=/, \"\", lib); "
		"sub(/ .*/, \"\", lib); state = 0; next }\n"
		"lib != \"libm.so.6\" && lib != \"libSDL2-2.0.so.0\" { next }\n"
		"/search cache=\\/etc\\/ld.so.cache/ { state = 1; next }\n"
		"state == 1 && /trying file=.*\\/i386-linux-gnu\\// { hit[lib] = 1 }\n"
		"{ state = 0 }\n"
		"/search path=/ { miss[lib] = 1 }\n"
		"END { if (hit[\"libm.so.6\"] && hit[\"libSDL2-2.0.so.0\"] && "
		"!miss[\"libm.so.6\"] && !miss[\"libSDL2-2.0.so.0\"]) "
		"print \"cache-used\"; else print \"cache-not-used\" }\n"
		"EOF\n"
		"LD_DEBUG=libs " DC " /opt/renguin-tests/i386/sdl-game headless "
		"2> /tmp/rg-lddebug.txt | " BB " tail -n 1\n"
		BB " awk -f /tmp/rg-cache.awk /tmp/rg-lddebug.txt\n"
		": > $D/etc/ld.so.cache\n"
		"LD_DEBUG=libs " DC " /opt/renguin-tests/i386/sdl-game headless "
		"2> /tmp/rg-lddebug.txt | " BB " tail -n 1\n"
		BB " awk -f /tmp/rg-cache.awk /tmp/rg-lddebug.txt\n"
		DC " /sbin/ldconfig\n"
		"rm -f /tmp/rg-lddebug.txt /tmp/rg-cache.awk /tmp/rg-ldconfig.txt", 0,
		"1\n1\n1\n1\nok\ncache-used\nok\ncache-not-used" },
	{ "i386.dynamic", "RENGUIN_TEST_ENV=1 " DC
		" /opt/renguin-tests/i386/dynamic x", 0,
		"hello ok\nauxv ok\nvdso ok\nvsyscall ok\ndlopen ok\nok" },
	// batch 18 (i386 ASLR): six runs; every one finds its program,
	// interpreter, vDSO, stack and mmap() areas below 0xffffe000 without
	// overlaps, and each of the five bases takes more than one value
	{ "i386.aslr", "for i in 1 2 3 4 5 6; do " DC
		" /opt/renguin-tests/i386/dynamic aslr; done > /tmp/rg-aslr.txt\n"
		BB " grep -c ' ok$' /tmp/rg-aslr.txt\n"
		"for f in 2 3 4 5 6; do " BB " cut -d' ' -f$f /tmp/rg-aslr.txt | "
		BB " sort -u | " BB " wc -l; done | " BB " awk '$1 >= 2 { n++ } "
		"END { print n + 0 }'\n"
		"cat /tmp/rg-aslr.txt >&2; rm -f /tmp/rg-aslr.txt", 0, "6\n5" },
	{ NULL, NULL, 0, NULL }
};


static void
run_debian_i386_checks()
{
	std::string loader = std::string(kDebianRoot) + "/usr/lib/ld-linux.so.2";
	std::string tests = std::string(kDebianRoot) + "/opt/renguin-tests/i386";
	// every x86_64 harness image has the i386 side: missing is a failure
	bool present = access(loader.c_str(), F_OK) == 0
		&& access((tests + "/dynamic").c_str(), X_OK) == 0
		&& access((tests + "/hello").c_str(), X_OK) == 0
		&& access((tests + "/sdl-game").c_str(), X_OK) == 0
		&& access((std::string(kRoot) + "/bin/busybox").c_str(), X_OK) == 0;
	report("i386.root_present", present, "%s: %s", kDebianRoot,
		present ? "ld-linux.so.2 and the i386 test programs present"
			: "no i386 side (ld-linux.so.2 or opt/renguin-tests/i386)");
	if (!present) {
		// each check is reported, none dropped
		for (int i = 0; kDebianI386Checks[i].name != NULL; i++) {
			report(kDebianI386Checks[i].name, false, "no i386 side in the "
				"Debian root");
		}
		return;
	}
	int index = 150;
	for (int i = 0; kDebianI386Checks[i].name != NULL; i++)
		run_root_check(kDebianI386Checks[i], index++);
}


/*!	Alpine's Chromium (the optional Chromium layer of the Linux root,
	root/build-chromium-root.sh): headless, without the GPU; with
	Chromium's sandbox since batch 17 (R6), but for --single-process.
*/
//! run(), with a line every 30 s while it runs, so the harness does not
//! take a long quiet Chromium run for a hang (90 s without serial output).
static std::string
run_with_heartbeat(const std::string& command)
{
	static volatile bool sChromeDone;
	sChromeDone = false;
	pthread_t heartbeat;
	pthread_create(&heartbeat, NULL, [](void*) -> void* {
		for (int i = 0; !sChromeDone; i++) {
			snooze(1000000);
			if (i % 30 == 29 && !sChromeDone) {
				printf("CE-INFO renguin chrome: running\n");
				fflush(stdout);
			}
		}
		return NULL;
	}, NULL);
	std::string output = run(command);
	sChromeDone = true;
	pthread_join(heartbeat, NULL);
	return output;
}


//! One headless --dump-dom run of Chromium with \a extraFlags; a check
//! named \a name, or only a CE-INFO line when \a informational.
static bool
run_chromium_dump(const char* name, const char* extraFlags,
	bool informational)
{
	// 150 s at most; a dump of the small local page takes 55-85 s in QEMU
	// without KVM (2-15 s with it). Batch 16: the flags are only what the
	// sandbox needs (--no-sandbox) and what a test asks for.
	std::string command = "rm -rf /tmp/rg-chrome; cd /tmp && "
		"{ timeout 150 /bin/linux /bin/sh -c '/usr/lib/chromium/chromium "
		"--headless "
		"--disable-dev-shm-usage --no-first-run "
		"--user-data-dir=/tmp/rg-chrome --enable-logging=stderr "
		+ std::string(extraFlags) + " --dump-dom "
		"file:///opt/renguin-data/chrome/index.html; "
		// the status as Linux sees it (128 + Linux signal number)
		"rc=$?; echo linux-status $rc >&2; exit $rc' "
		"> /tmp/rg-chrome.out 2> /tmp/rg-chrome.err; "
		"printf 'CE-RC:%d\\n' $?; }; "
		+ std::string(kRoot) + "/bin/busybox grep -o "
		"'renguin-chromium-ok[^<]*' /tmp/rg-chrome.out";
	bigtime_t started = system_time();
	std::string output = run_with_heartbeat(command);
	bigtime_t took = system_time() - started;
	int status = -1;
	size_t marker = output.find("CE-RC:");
	if (marker != std::string::npos)
		status = atoi(output.c_str() + marker + 6);
	// The page's DOM, with the script's result, is what is checked; the
	// exit status is reported.
	// --single-process is not a supported Chromium mode (Chromium's
	// process-model documentation: for testing only, not supported). After
	// the dump, its shutdown calls a virtual function of a freed object
	// (rax 0xefefefefefefefef, PartitionAlloc's freed-memory pattern) at
	// chromium+0x5a453aa, "call *0x68(%rax)". That is a non-canonical
	// address, so the CPU raises #GP. Alpine's Chromium 158 does the same on
	// a Linux host (bwrap in the same root: exit 139, SIGSEGV, 3 of 3 runs,
	// same instruction). Under Renguin the #GP arrives as SIGBUS (status
	// 135). Linux sends SIGSEGV with SI_KERNEL for a #GP, which is a
	// separate, known difference. So for this mode a death by SIGSEGV or
	// SIGBUS (or the 191 seen before) after a complete dump is Chromium's
	// own, and the check passes with the status named. The normal process
	// model (dump_dom_multi) must still exit 0.
	bool singleProcess = strstr(extraFlags, "--single-process") != NULL;
	bool domDumped = output.find("renguin-chromium-ok 123 number 42")
		!= std::string::npos;
	bool upstreamShutdownCrash = singleProcess && domDumped
		&& (status == 128 + 11 || status == 128 + 7 || status == 191);
	bool pass = domDumped && (status == 0 || upstreamShutdownCrash);
	std::string errors;
	if (!pass) {
		// Chromium's own error lines, then the last lines of its child
		// processes (whose log lines start with another PID than the
		// browser's first line), then the end of the log.
		errors = run(std::string(kRoot) + "/bin/busybox sh -c \"grep -E "
			"'FATAL|ERROR|Check failed|Received signal|linux-status' "
			"/tmp/rg-chrome.err "
			"| grep -v -E 'dbus|udev|angle_platform|egl_util|gl_display' "
			"| cut -c 1-300 | head -n 25; "
			"first=\\$(head -c 12 /tmp/rg-chrome.err | cut -d: -f1 "
			"| cut -c 2-); "
			"grep '^\\[' /tmp/rg-chrome.err | grep -v \\\"^.\\$first:\\\" "
			"| grep -v -E 'dbus|udev' | cut -c 1-300 | tail -n 15; "
			"tail -c 400 /tmp/rg-chrome.err\"");
	}
	if (informational) {
		printf("CE-INFO renguin %s: %s, exit %d, %.1f s, output [%s]\n", name,
			pass ? "works" : "fails", status, took / 1000000.0,
			one_line(output).c_str());
	} else {
		report(name, pass, "exit %d%s, %.1f s, output [%s]", status,
			upstreamShutdownCrash ? " (Chromium's own --single-process "
				"shutdown crash, after the dump; also on Linux)" : "",
			took / 1000000.0, one_line(output).c_str());
	}
	size_t start = 0;
	while (start < errors.size()) {
		size_t end = errors.find('\n', start);
		if (end == std::string::npos)
			end = errors.size();
		if (end > start) {
			printf("CE-INFO renguin %s: %s\n", name,
				errors.substr(start, end - start).c_str());
		}
		start = end + 1;
	}
	fflush(stdout);
	run("rm -rf /tmp/rg-chrome /tmp/rg-chrome.out /tmp/rg-chrome.err");
	return pass;
}


/*!	Batch 16 (review of PR 63): ends every Linux Chromium process (and its
	crash handler) natively; returns how many there were. Haiku keeps the
	host path of a team's binary in its arguments, which name
	".../usr/lib/chromium/".
*/
static int
kill_chromium_teams()
{
	int killed = 0;
	team_info team;
	int32 cookie = 0;
	while (get_next_team_info(&cookie, &team) == B_OK) {
		if (strstr(team.args, "/usr/lib/chromium/") != NULL
			&& kill_team(team.team) == B_OK) {
			killed++;
		}
	}
	return killed;
}


/*!	Batch 12 (hardware report, 2026-11-21): plain "chromium" in a window,
	with Chromium's process model and Alpine's launcher (so the flags of
	/etc/chromium/renguin.conf, without --single-process), on Renga's
	Wayland compositor. On the batch 11 image it exited at once with no
	window (zygote and GPU process, launch error 1002). Passes when the
	renderer process ran the page's script (its console line) and the
	browser is still running after \a seconds.
*/
static void
run_chromium_window(const char* name, int seconds)
{
	// harness boots have no desktop session: start Renga's compositor
	// when its socket is missing (it stays: the wayland suites later find
	// it running, as after the launch daemon started it)
	// fix/xdg-runtime-private: the compositor makes the user's runtime
	// directory itself
	std::string socketText = runtime_dir() + "/wayland-0";
	const char* socketPath = socketText.c_str();
	if (access(socketPath, F_OK) != 0) {
		run("/boot/system/servers/wayland_compositor > /dev/null 2>&1 &");
		for (int i = 0; i < 100 && access(socketPath, F_OK) != 0; i++)
			snooze(100000);
	}
	if (access(socketPath, F_OK) != 0) {
		report(name, false, "no Wayland compositor (%s missing)", socketPath);
		return;
	}
	char command[1600];
	snprintf(command, sizeof(command),
		"rm -rf /tmp/rg-chrome-win; cd /tmp && "
		"{ timeout %d /bin/linux /bin/sh -c 'chromium "
		"--user-data-dir=/tmp/rg-chrome-win --no-first-run "
		"--disable-dev-shm-usage --enable-logging=stderr "
		"file:///opt/renguin-data/chrome/index.html; "
		"rc=$?; echo linux-status $rc >&2; exit $rc' "
		"> /dev/null 2> /tmp/rg-chrome-win.err; "
		"printf 'CE-RC:%%d\\n' $?; }; "
		"true; "
		"%s/bin/busybox grep -c -E 'CONSOLE.*renguin-chromium-ok 123 number "
		"42' /tmp/rg-chrome-win.err", seconds, kRoot);
	bigtime_t started = system_time();
	std::string output = run_with_heartbeat(command);
	bigtime_t took = system_time() - started;
	// what is left of it (pkill -f cannot find it: Renguin's
	// /proc/<pid>/cmdline of another process is a 64-character copy)
	kill_chromium_teams();
	int status = -1;
	size_t marker = output.find("CE-RC:");
	if (marker != std::string::npos)
		status = atoi(output.c_str() + marker + 6);
	std::string count = marker != std::string::npos
		? output.substr(output.find('\n', marker) + 1) : "";
	bool ran = atoi(count.c_str()) > 0;
	// timeout ends a browser that is still running with status 124
	bool stayed = status == 124 || status == 143;
	bool pass = ran && stayed;
	report(name, pass, "page script ran %d, still running after %d s %d "
		"(exit %d, %.1f s)", ran, seconds, stayed, status,
		took / 1000000.0);
	// Chromium's own error lines and the processes' last words, always:
	// this is the check that says why a windowed Chromium stops
	std::string errors = run(std::string(kRoot) + "/bin/busybox sh -c \"grep "
		"-E 'FATAL|ERROR|Check failed|Received signal|CRASHING|linux-status|"
		"error_code|exit_code|1002|zygote|Zygote|[Nn]etwork.service|"
		"utility' /tmp/rg-chrome-win.err "
		"| grep -v -E 'dbus|udev|angle_platform|egl_util|gl_display' "
		"| cut -c 1-300 | head -n 30; tail -c 600 /tmp/rg-chrome-win.err\"");
	size_t start = 0;
	while (start < errors.size()) {
		size_t end = errors.find('\n', start);
		if (end == std::string::npos)
			end = errors.size();
		if (end > start) {
			printf("CE-INFO renguin %s: %s\n", name,
				errors.substr(start, end - start).c_str());
		}
		start = end + 1;
	}
	fflush(stdout);
	run("rm -rf /tmp/rg-chrome-win /tmp/rg-chrome-win.err");
}


//! The value of "RESULT <key> <value>" in \a output ("" if missing).
static std::string
result_value(const std::string& output, const char* key)
{
	std::string marker = std::string("RESULT ") + key + " ";
	size_t start = output.find(marker);
	if (start == std::string::npos)
		return "";
	start += marker.size();
	size_t end = output.find('\n', start);
	return output.substr(start, end == std::string::npos ? std::string::npos
		: end - start);
}


/*!	The size of the compositor's window whose title contains \a title, as
	app_server has it (the frame without Renga's border and tab), as
	"<w>x<h>"; "none" if there is none.
*/
static std::string
compositor_window_size(const char* title)
{
	team_info team;
	int32 cookie = 0;
	while (get_next_team_info(&cookie, &team) == B_OK) {
		if (strstr(team.args, "wayland_compositor") == NULL)
			continue;
		int32 count = 0;
		int32* tokens = get_token_list(team.team, &count);
		std::string size = "none";
		for (int32 i = 0; tokens != NULL && i < count; i++) {
			client_window_info* info = get_window_info(tokens[i]);
			if (info == NULL)
				continue;
			if (strstr(info->name, title) != NULL) {
				size = std::to_string(info->window_right - info->window_left
					+ 1) + "x" + std::to_string(info->window_bottom
					- info->window_top + 1);
			}
			free(info);
		}
		free(tokens);
		return size;
	}
	return "none (no compositor)";
}


//! Lines of the kernel log that report a fault of a Linux Chromium thread.
static int
chromium_faults_logged(bool all = false)
{
	std::string count = run(all
		? "grep -c 'foreign ABI fault: thread [0-9]* (team' /var/log/syslog "
			"2>/dev/null"
		: "grep -c 'foreign ABI fault: thread .*(team [0-9]*, chromium)' "
			"/var/log/syslog 2>/dev/null");
	return atoi(count.c_str());
}


/*!	Batch 16: Linux Chromium usable in a window (root chrome/usable.sh, the
	pages media.html and play.html), with the flags users get (Alpine's
	launcher and /etc/chromium/renguin.conf: no sandbox, the zygote and the
	GPU process as on Linux). Nothing needs a network.
	  chrome.usable_processes   a zygote, a renderer and exactly one GPU
	                            process start with no GPU process failure
	                            (process tree from /proc/<pid>/status; the
	                            GPU process's own log line)
	  chrome.usable_script      the page's script ran
	  chrome.usable_window_size --window-size=900,700 is the size of the
	                            compositor's window (app_server's frame,
	                            without Renga's border and tab)
	  chrome.usable_video       a clip recorded in the page (canvas,
	                            MediaRecorder, VP8) plays in a <video>:
	                            at least 10 frames and 1 s
	  chrome.usable_download    that clip (a blob download) and a
	                            loopback HTTP attachment (busybox nc) are
	                            complete in ~/Downloads, nothing partial
	  chrome.usable_video_file  a second browser plays the downloaded
	                            clip from ~/Downloads (file://)
	  chrome.usable_quit        both browsers end on SIGTERM with status
	                            0 within 30 s, leave no Chromium process
	                            (counted from /proc: pgrep -f cannot see
	                            them) and no crash dump, their logs report
	                            no crashed or failed child, and no Linux
	                            thread faulted during the run (the
	                            kernel's fault log holds 64 per boot: a
	                            full log fails the check)
*/
static void
run_chromium_usable()
{
	std::string socketText = runtime_dir() + "/wayland-0";
	const char* socketPath = socketText.c_str();
	if (access(socketPath, F_OK) != 0) {
		report("chrome.usable_script", false, "no Wayland compositor (%s "
			"missing)", socketPath);
		return;
	}
	int faultsBefore = chromium_faults_logged(true);
	// usable.sh says when its page is up (/tmp/rg-chrome-use.ready); the
	// window is measured here, on Renga's side, and the size handed back
	static volatile bool sUsableDone;
	sUsableDone = false;
	// get_token_list() and get_window_info() need an app_server connection
	BApplication* application = be_app == NULL
		? new BApplication("application/x-vnd.Renga-renguin_test") : NULL;
	unlink("/tmp/rg-chrome-use.ready");
	unlink("/tmp/rg-chrome-use.window");
	pthread_t measurer;
	pthread_create(&measurer, NULL, [](void*) -> void* {
		while (!sUsableDone
			&& access("/tmp/rg-chrome-use.ready", F_OK) != 0) {
			snooze(200000);
		}
		if (sUsableDone)
			return NULL;
		std::string size = compositor_window_size(
			"Renguin Chromium media test");
		FILE* file = fopen("/tmp/rg-chrome-use.window", "w");
		if (file != NULL) {
			fprintf(file, "%s\n", size.c_str());
			fclose(file);
		}
		return NULL;
	}, NULL);
	bigtime_t started = system_time();
	std::string output = run_with_heartbeat("cd /tmp && timeout 400 "
		"/bin/linux /bin/sh /opt/renguin-data/chrome/usable.sh 2>&1");
	bigtime_t took = system_time() - started;
	sUsableDone = true;
	pthread_join(measurer, NULL);
	delete application;
	int faults = chromium_faults_logged(true) - faultsBefore;

	std::string processes = result_value(output, "processes");
	int zygote = 0, renderer = 0, gpu = 0, utility = 0, gpuFailures = -1;
	sscanf(processes.c_str(), "zygote=%d renderer=%d gpu=%d utility=%d "
		"gpu_failures=%d", &zygote, &renderer, &gpu, &utility, &gpuFailures);
	// one GPU process start and no GPU process failure (a restart shows as
	// a second start)
	report("chrome.usable_processes", zygote >= 1 && renderer >= 1
			&& gpu == 1 && gpuFailures == 0, "%s (%.1f s for the whole run)",
		processes.c_str(), took / 1000000.0);

	std::string script = result_value(output, "script");
	report("chrome.usable_script", script.find("renguin-script-ok 123")
		== 0, "[%s]", script.c_str());

	// --window-size is the window as Chromium draws it (its tab strip,
	// toolbar and page; Renga adds its border and tab outside), measured
	// on the compositor's side. Chromium's own outerWidth/outerHeight count
	// the shadow insets of its client-side frame, which it does not draw
	// with Renga's frame (batch 16, screenshot of run 20261128-174931), so
	// they are only reported.
	std::string window = result_value(output, "window");
	std::string size = result_value(output, "size");
	report("chrome.usable_window_size", window == "900x700",
		"compositor window %s (want 900x700 for --window-size=900,700); "
		"page [%s]", window.c_str(), size.c_str());

	std::string video = result_value(output, "video");
	std::string mediaError = result_value(output, "media_error");
	report("chrome.usable_video", video.find("renguin-video-ok") == 0
		&& mediaError.empty(), "[%s]%s%s", video.c_str(),
		mediaError.empty() ? "" : " ", mediaError.c_str());

	std::string clip = result_value(output, "download_clip");
	std::string http = result_value(output, "download_http");
	std::string partial = result_value(output, "partial");
	int clipStarted = -1, clipFile = -2, httpFile = -1, httpWant = -2;
	sscanf(clip.c_str(), "started=%d file=%d", &clipStarted, &clipFile);
	sscanf(http.c_str(), "file=%d want=%d", &httpFile, &httpWant);
	report("chrome.usable_download", clipStarted > 0
			&& clipStarted == clipFile && httpFile == httpWant
			&& partial == "0", "clip %s, http %s, partial %s",
		clip.c_str(), http.c_str(), partial.c_str());

	std::string fileVideo = result_value(output, "file_video");
	std::string fileError = result_value(output, "file_media_error");
	report("chrome.usable_video_file", fileVideo.find(
			"renguin-file-video-ok") == 0, "[%s]%s%s", fileVideo.c_str(),
		fileError.empty() ? "" : " ", fileError.c_str());

	std::string first = result_value(output, "quit_first");
	std::string second = result_value(output, "quit_second");
	// the kernel logs at most 64 faults of Linux threads per boot
	// (foreign_personality_fault()): past that, faults are not counted
	const int kFaultLogCap = 64;
	bool faultsCounted = faultsBefore + faults < kFaultLogCap;
	bool clean = first.find("rc=0 ") == 0 && second.find("rc=0 ") == 0
		&& first.find(" left=0 dumps=0 crashes=0") != std::string::npos
		&& second.find(" left=0 dumps=0 crashes=0") != std::string::npos
		&& faults == 0 && faultsCounted;
	report("chrome.usable_quit", clean, "first [%s], second [%s], %d "
		"Linux thread faults logged during the run%s (%d before; the kernel "
		"logs at most %d per boot)", first.c_str(), second.c_str(), faults,
		faultsCounted ? "" : ", LOG FULL: faults not counted",
		faultsBefore, kFaultLogCap);

	if (output.find("RESULT done") == std::string::npos
		|| !clean || video.empty() || fileVideo.empty()) {
		// the whole script output says why
		size_t start = 0;
		while (start < output.size()) {
			size_t end = output.find('\n', start);
			if (end == std::string::npos)
				end = output.size();
			if (end > start) {
				printf("CE-INFO renguin chrome.usable: %s\n",
					output.substr(start, end - start).c_str());
			}
			start = end + 1;
		}
	} else {
		size_t start = 0;
		while ((start = output.find("INFO ", start)) != std::string::npos) {
			size_t end = output.find('\n', start);
			printf("CE-INFO renguin chrome.usable: %s\n", output.substr(
				start + 5, end == std::string::npos ? std::string::npos
					: end - start - 5).c_str());
			start = end == std::string::npos ? output.size() : end;
		}
	}
	// batch 17 (R6, re-review of PR #109): on any failure, every error
	// line of all of Chromium's processes (its deliberate crashes on a
	// failed CHECK name the file and line), and the download's server
	if (output.find("RESULT done") == std::string::npos || !clean
		|| video.empty() || fileVideo.empty()
		|| output.find("download_http file=65536") == std::string::npos) {
		std::string log = run(std::string(kRoot) + "/bin/busybox sh -c \"grep "
			"-a -E 'FATAL|ERROR|Check failed|CRASHING|Received signal|"
			"DCHECK|NOTREACHED|exited unexpectedly' /tmp/rg-chrome-use.err "
			"| grep -v -E 'dbus|udev|angle_platform|egl_util|gl_display|"
			"drm|file_io_posix|cpufreq' | cut -c 1-260 | tail -n 40\"");
		size_t start = 0;
		while (start < log.size()) {
			size_t end = log.find('\n', start);
			if (end == std::string::npos)
				end = log.size();
			if (end > start) {
				printf("CE-INFO renguin chrome.usable.err: %s\n",
					log.substr(start, end - start).c_str());
			}
			start = end + 1;
		}
	}
	fflush(stdout);
}


/*!	Batch 17 (R6): Chromium's own sandbox, both layers, as Linux shows it
	(linux/chrome-sandbox-probe.c, whose expectations were taken from the
	same Chromium on a Linux host):
	  chrome.sandbox_layers  chrome://sandbox (read over the DevTools pipe;
	                         headless --dump-dom cannot load chrome:// pages)
	                         reports the namespace layer with PID and
	                         network namespaces, seccomp-bpf with TSYNC, and
	                         "You are adequately sandboxed."
	  chrome.sandbox_sigsys  a renderer's forbidden call (reboot(), 169,
	                         made by its main thread through ptrace: the
	                         call's number changed at a syscall-enter-stop)
	                         is trapped by the renderer's seccomp-bpf policy:
	                         SIGSYS with si_code SYS_SECCOMP, si_syscall 169,
	                         si_arch AUDIT_ARCH_X86_64, and Chromium's own
	                         handler ends the renderer ("seccomp-bpf failure
	                         in syscall")
	  chrome.sandbox_page    the page rendered in a sandboxed renderer
*/
static void
run_chromium_sandbox()
{
	std::string command = std::string("rm -rf /tmp/rg-chrome-sb; cd /tmp && "
		"timeout 240 /bin/linux /bin/sh -c '") + kWork
		+ "/chrome-sandbox-probe /usr/lib/chromium/chromium /tmp/rg-chrome-sb "
		"169 file:///opt/renguin-data/chrome/index.html --disable-gpu "
		"--disable-dev-shm-usage --enable-logging=stderr' "
		"2> /tmp/rg-chrome-sb.err; echo probe-status $?";
	bigtime_t started = system_time();
	std::string output = run_with_heartbeat(command);
	bigtime_t took = system_time() - started;
	std::string errors = run(std::string(kRoot) + "/bin/busybox grep -a -o "
		"'seccomp-bpf failure in syscall nr=0x[0-9a-f]*' /tmp/rg-chrome-sb.err");

	std::string sandbox;
	size_t start = 0;
	while (start < output.size()) {
		size_t end = output.find('\n', start);
		if (end == std::string::npos)
			end = output.size();
		std::string line = output.substr(start, end - start);
		if (line.compare(0, 8, "SANDBOX ") == 0)
			sandbox += line.substr(8) + "; ";
		start = end + 1;
	}
	bool layers = sandbox.find("Layer 1 Sandbox\tNamespace") != std::string::npos
		&& sandbox.find("PID namespaces\tYes") != std::string::npos
		&& sandbox.find("Network namespaces\tYes") != std::string::npos
		&& sandbox.find("Seccomp-BPF sandbox\tYes") != std::string::npos
		&& sandbox.find("Seccomp-BPF sandbox supports TSYNC\tYes")
			!= std::string::npos
		&& sandbox.find("You are adequately sandboxed.") != std::string::npos;
	report("chrome.sandbox_layers", layers, "%.1f s, chrome://sandbox [%s]",
		took / 1000000.0, one_line(sandbox).c_str());

	bool sigsys = output.find("RESULT sigsys code 1 syscall 169 arch "
			"0xc000003e") != std::string::npos
		&& output.find("RESULT renderer_end gone") != std::string::npos
		// (a renderer still starting has no policy yet; the probe tries
		// again, and every renderer whose call ran must trap later)
		&& output.find("RESULT unfiltered_left 0") != std::string::npos
		// (fix/seccomp-status-visible: and no call ran unfiltered in a
		// thread that already showed Seccomp: 2)
		&& output.find("RESULT unfiltered_with_seccomp") == std::string::npos
		// (review of #113: nor one whose seccomp mode was not shown)
		&& output.find("RESULT unfiltered_seccomp_unknown")
			== std::string::npos
		&& errors.find("seccomp-bpf failure in syscall nr=0xa9")
			!= std::string::npos;
	std::string results;
	start = 0;
	while (start < output.size()) {
		size_t end = output.find('\n', start);
		if (end == std::string::npos)
			end = output.size();
		std::string line = output.substr(start, end - start);
		if (line.compare(0, 7, "RESULT ") == 0
			|| line.compare(0, 5, "INFO ") == 0
			|| line.compare(0, 13, "probe-status ") == 0) {
			results += line + "; ";
		}
		start = end + 1;
	}
	report("chrome.sandbox_sigsys", sigsys, "%s handler: [%s]",
		results.c_str(), one_line(errors).c_str());
	report("chrome.sandbox_page", output.find("RESULT page renguin-chromium-ok "
			"123 number 42") != std::string::npos, "%s", results.c_str());
	if (!layers || !sigsys) {
		std::string log = run(std::string(kRoot) + "/bin/busybox sh -c \"grep "
			"-a -E 'FATAL|ERROR|Check failed|Received signal|CRASHING' "
			"/tmp/rg-chrome-sb.err | grep -v -E 'dbus|udev|angle_platform|"
			"egl_util|gl_display' | cut -c 1-300 | head -n 25\"");
		start = 0;
		while (start < log.size()) {
			size_t end = log.find('\n', start);
			if (end == std::string::npos)
				end = log.size();
			if (end > start) {
				printf("CE-INFO renguin chrome.sandbox: %s\n",
					log.substr(start, end - start).c_str());
			}
			start = end + 1;
		}
		fflush(stdout);
	}
	kill_chromium_teams();
	run("rm -rf /tmp/rg-chrome-sb /tmp/rg-chrome-sb.err");
}


static void
run_chromium_check()
{
	std::string binary = std::string(kRoot) + "/usr/lib/chromium/chromium";
	if (access(binary.c_str(), F_OK) != 0) {
		printf("CE-INFO renguin: no Chromium in the Linux root (build with "
			"ce-test.py --linux-chromium); chrome.dump_dom not checked\n");
		fflush(stdout);
		return;
	}
	// Everything in the browser process (renderer, network and GPU
	// threads): works under Renguin. (An unsupported Chromium mode; its
	// shutdown crash after the dump is Chromium's own, see
	// run_chromium_dump().)
	// (batch 17, R6: the single process has no zygote, so no sandbox:
	// --no-sandbox here only; every other check runs sandboxed)
	run_chromium_dump("chrome.dump_dom",
		"--single-process --no-sandbox --disable-gpu", false);
	// Chromium's normal process model (browser, renderer and utility
	// processes over Mojo). Batch 3: worked in 3 of 5 runs; the failing
	// runs' children "terminated after 15 seconds with no connection".
	// Batch 10 traced it (trace_process with trace_buffer): the children's
	// Mojo channels work; the browser's process launcher thread did not get
	// the CPU for 8-36 s at a time under one emulated CPU, so it did not
	// finish launching (Unpause of the child's channel) within Chromium's
	// 15 s connection timeout. Renguin now applies Chromium's thread nice
	// values (background threads lower), and the check runs five times.
	// Batch 16: with the zygote and the GPU process too (no --no-zygote,
	// --in-process-gpu or --disable-gpu any more: SCM_CREDENTIALS,
	// capset() and /proc/<pid>/task's link count).
	int works = 0;
	const int kRuns = 5;
	for (int i = 0; i < kRuns; i++) {
		if (run_chromium_dump("chrome.dump_dom_multi_run", "", true))
			works++;
	}
	report("chrome.dump_dom_multi", works == kRuns, "%d of %d runs",
		works, kRuns);
	run_chromium_sandbox();
	run_chromium_window("chrome.window_multi", 90);
	// batch 16: the compositor run_chromium_window() started is still up
	run_chromium_usable();
}


/*!	wine.window (run_wine_checks()): Renga's compositor started as
	run_chromium_window() does when no session runs; Wine reaches
	Xwayland as an X11 program, DISPLAY=<runtime>/X0 with the cookie
	(XAUTHORITY), as the linux command sets it.
*/
static void
run_wine_window(const std::string& env)
{
	std::string runtime = runtime_dir();
	std::string socketText = runtime + "/wayland-0";
	std::string xSocket = runtime + "/X0";
	if (access(socketText.c_str(), F_OK) != 0) {
		run("/boot/system/servers/wayland_compositor > /dev/null 2>&1 &");
		for (int i = 0; i < 100 && access(xSocket.c_str(), F_OK) != 0; i++)
			snooze(100000);
	}
	if (access("/boot/system/bin/Xwayland", X_OK) != 0
		|| access(xSocket.c_str(), F_OK) != 0) {
		report("wine.window", false, "no Xwayland socket %s (Xwayland %s)",
			xSocket.c_str(), access("/boot/system/bin/Xwayland", X_OK) == 0
				? "installed" : "not installed");
		return;
	}
	// get_token_list() and get_window_info() need an app_server connection
	BApplication* application = be_app == NULL
		? new BApplication("application/x-vnd.Renga-renguin_test") : NULL;
	run(env + "export DISPLAY=" + xSocket + " XAUTHORITY=" + runtime
		+ "/Xauthority; cd /tmp && { timeout 300 $W64 notepad "
		"> /tmp/rg-wine-notepad.log 2>&1 & }");
	bigtime_t started = system_time();
	std::string size = "none";
	for (int i = 0; i < 1200 && size.compare(0, 4, "none") == 0; i++) {
		snooze(100000);
		size = compositor_window_size("Notepad");
		if (i % 300 == 299) {
			printf("CE-INFO renguin wine: waiting for the window\n");
			fflush(stdout);
		}
	}
	bool shown = size.compare(0, 4, "none") != 0;
	if (shown) {
		snooze(2000000);
		printf("CE-HOST screenshot wine_window\n");
		fflush(stdout);
		snooze(1000000);
	}
	delete application;
	report("wine.window", shown, "a window titled \"Notepad\": %s after "
		"%.0f s%s%s", size.c_str(), (system_time() - started) / 1000000.0,
		shown ? "" : "; log: ", shown ? "" : one_line(run(
			"tail -c 500 /tmp/rg-wine-notepad.log")).c_str());
}


/*!	batch 18 (R16 PR 4): Wine from the Debian root's optional Wine layer
	(root/build-debian-root.sh, layers wine and wine-i386: Debian 13's
	wine64 and wine32:i386, the classic multiarch build, 10.0), in images
	built with ce-test.py --wine (renga-* only; not in Renga's images:
	architect's decision 4 of the R16 brief). Wine runs through busybox's
	chroot like the other Debian programs; its prefix is a directory of the
	user's (/boot/home/rg-wine-prefix, removed afterwards), its wineserver
	socket Wine's own /tmp/.wine-<uid> (Linux programs share Haiku's /tmp).
	The headless parts run without DISPLAY and WAYLAND_DISPLAY (Wine's null
	driver); Mono and Gecko are not installed (WINEDLLOVERRIDES).
	  wine.prefix          wineboot --init makes a 64-bit prefix with
	                       syswow64
	  wine.cmd             the 64-bit cmd.exe (/usr/lib/wine/wine64) and
	                       the 32-bit syswow64\cmd.exe each print their
	                       PROCESSOR_ARCHITECTURE (AMD64, then x86); the
	                       32-bit one runs on Wine's i386 loader (the
	                       classic multiarch path: no wow64.dll loaded)
	  wine.win16_refused   a Win16 program (a minimal NE image written
	                       here: Wine starts winevdm.exe for it) fails
	                       cleanly and for the right reason: a non-zero
	                       exit within 120 s, winevdm's own messages and
	                       "modify_ldt: Invalid argument" in Wine's
	                       output (the image is minimal: winevdm then
	                       rejects it as a DOS program), no unhandled
	                       exception, backtrace or unimplemented function,
	                       no Linux thread fault in the kernel log. Renguin's LDT is
	                       data-only (R13), so 16-bit code cannot run.
	  wine.window          notepad (a builtin Wine program) through
	                       Xwayland: a Renga window titled "Notepad" on
	                       the compositor (screenshot wine_window); then
	                       wineserver -k ends every Wine process
*/
static const char* kWinePrefix = "/boot/home/rg-wine-prefix";

static void
run_wine_checks()
{
	std::string wine64 = std::string(kDebianRoot) + "/usr/lib/wine/wine64";
	std::string wine32 = std::string(kDebianRoot) + "/usr/lib/wine/wine";
	if (access(wine64.c_str(), X_OK) != 0) {
		printf("CE-INFO renguin: no Wine layer in the Debian root (build "
			"with ce-test.py --wine, renga-* profiles); wine.* not "
			"checked\n");
		fflush(stdout);
		return;
	}
	bool present = access(wine32.c_str(), X_OK) == 0;
	report("wine.present", present, "wine64 %s, wine (i386) %s",
		"present", present ? "present" : "missing");

	// the environment of every Wine run: the user's prefix, no display
	char environment[700];
	snprintf(environment, sizeof(environment),
		"R=%s; D=%s; export HOME=/boot/home WINEPREFIX=%s WINEDEBUG=-all "
		"WINEDLLOVERRIDES='mscoree,mshtml=' LANG=C; "
		"unset DISPLAY WAYLAND_DISPLAY XAUTHORITY; "
		"W64=\"$R/bin/busybox chroot $D /usr/lib/wine/wine64\"; "
		"WS=\"$R/bin/busybox chroot $D /usr/lib/wine/wineserver\"; ",
		kRoot, kDebianRoot, kWinePrefix);
	const std::string env = environment;
	int faultsBefore = chromium_faults_logged(true);

	// wine.prefix
	bigtime_t started = system_time();
	std::string output = run_with_heartbeat(env + "rm -rf $WINEPREFIX; "
		"cd /tmp && timeout 600 $W64 wineboot --init "
		"> /tmp/rg-wine-boot.log 2>&1; echo \"rc $?\"; "
		// Wine writes system.reg when its wineserver exits (about 3 s
		// after the last client): wait for that before looking
		"timeout 60 $WS -w; "
		"[ -d $WINEPREFIX/drive_c/windows/syswow64 ] && echo syswow64; "
		"[ -f $WINEPREFIX/system.reg ] && echo registry");
	bool prefix = output.find("rc 0") != std::string::npos
		&& output.find("syswow64") != std::string::npos
		&& output.find("registry") != std::string::npos;
	report("wine.prefix", prefix, "%s, %.0f s%s%s", one_line(output).c_str(),
		(system_time() - started) / 1000000.0, prefix ? "" : "; log: ",
		prefix ? "" : one_line(run("tail -c 600 /tmp/rg-wine-boot.log"))
			.c_str());
	if (output.find("rc 0") == std::string::npos) {
		// diagnosis when wineboot itself fails (2026-12-13: zlib1.dll not
		// found, so user32.dll did not load): the loader's errors and
		// unresolved imports, one CE-INFO line each. A second wineboot on
		// the same prefix; its trace goes through grep, not to /boot
		std::string trace = run(env + "timeout 60 $WS -k > /dev/null 2>&1; "
			"cd /tmp && WINEDEBUG=err+module,warn+module,+loaddll "
			"timeout 300 $W64 wineboot --init 2>&1 | "
			"grep -i -E 'err:|warn:module|not found|unimplemented' | "
			"head -40 | cut -c1-240; timeout 60 $WS -w");
		size_t start = 0;
		while (start < trace.size()) {
			size_t end = trace.find('\n', start);
			if (end == std::string::npos)
				end = trace.size();
			if (end > start)
				printf("CE-INFO renguin wine trace: %s\n",
					trace.substr(start, end - start).c_str());
			start = end + 1;
		}
		fflush(stdout);
	}

	// wine.cmd
	started = system_time();
	output = run_with_heartbeat(env + "cd /tmp && "
		"timeout 300 $W64 cmd /c echo %PROCESSOR_ARCHITECTURE% "
		"2> /tmp/rg-wine-cmd64.err | tr -d '\\r'; "
		"WINEDEBUG=+loaddll timeout 300 $W64 "
		"'C:\\windows\\syswow64\\cmd.exe' /c echo %PROCESSOR_ARCHITECTURE% "
		"2> /tmp/rg-wine-cmd32.err | tr -d '\\r'; "
		// +loaddll prints Windows paths with doubled backslashes
		// (L"C:\\windows\\syswow64\\kernel32.dll")
		"if grep -q -i 'syswow64[\\\\]*kernel32\\.dll' "
		"/tmp/rg-wine-cmd32.err; then "
		"if grep -q -i '[\\\\]wow64\\.dll' /tmp/rg-wine-cmd32.err; then "
		"echo wow64; "
		"else echo classic; fi; else echo no-loaddll; fi");
	while (!output.empty() && output.back() == '\n')
		output.pop_back();
	report("wine.cmd", output == "AMD64\nx86\nclassic", "[%s] (want "
		"[AMD64|x86|classic]), %.0f s%s%s", one_line(output).c_str(),
		(system_time() - started) / 1000000.0,
		output == "AMD64\nx86\nclassic" ? "" : "; stderr: ",
		output == "AMD64\nx86\nclassic" ? "" : one_line(run(
			"tail -c 300 /tmp/rg-wine-cmd64.err; echo ' / '; "
			"grep -v -i loaddll /tmp/rg-wine-cmd32.err | tail -c 300"))
			.c_str());

	// wine.win16_refused: an "MZ" header pointing at an "NE" header whose
	// ne_exetyp (offset 0x36) is 2, Windows: what Wine takes for Win16
	FILE* file = fopen("/boot/home/rg-wine-prefix/drive_c/win16.exe", "wb");
	if (file != NULL) {
		unsigned char image[0x80] = {};
		image[0] = 'M';
		image[1] = 'Z';
		image[0x3c] = 0x40;
		image[0x40] = 'N';
		image[0x41] = 'E';
		image[0x40 + 0x36] = 2;
		fwrite(image, 1, sizeof(image), file);
		fclose(file);
	}
	started = system_time();
	output = run_with_heartbeat(env + "cd /tmp && "
		"timeout 120 $W64 'C:\\win16.exe' > /tmp/rg-wine-win16.log 2>&1; "
		"echo \"rc $?\"; grep -c -i -E "
		"'unhandled|backtrace|page fault|unimplemented function' "
		"/tmp/rg-wine-win16.log; grep -c 'modify_ldt: Invalid argument' "
		"/tmp/rg-wine-win16.log; grep -c '^winevdm:' /tmp/rg-wine-win16.log");
	int status = -1, crashes = -1, ldtRefusals = -1, winevdmLines = -1;
	sscanf(output.c_str(), "rc %d\n%d\n%d\n%d", &status, &crashes,
		&ldtRefusals, &winevdmLines);
	int faults = chromium_faults_logged(true) - faultsBefore;
	// Wine must take the Win16 path (winevdm.exe runs and reports) and
	// the refusal must be the LDT's: krnl386's 16-bit segments fail in
	// modify_ldt() with EINVAL. Any other failure (an unimplemented
	// function, a missing DLL) is not this check's pass. The image is
	// minimal: after the LDT refusals LoadModule16() rejects it as a bad
	// format and winevdm reports a DOS application, so the check shows
	// a clean refusal, not a valid Win16 program reaching 16-bit code.
	bool refused = file != NULL && status != 0 && status != 124
		&& status < 128 && crashes == 0 && ldtRefusals > 0
		&& winevdmLines > 0 && faults == 0;
	report("wine.win16_refused", refused, "exit %d (want non-zero, not a "
		"timeout or signal), %d crash lines, %d modify_ldt refusals and %d "
		"winevdm lines (want some of each), %d Linux thread faults logged, "
		"%.0f s; output: %s ... %s",
		status, crashes, ldtRefusals, winevdmLines, faults,
		(system_time() - started) / 1000000.0,
		one_line(run("grep -v modify_ldt /tmp/rg-wine-win16.log "
			"| head -c 300")).c_str(),
		one_line(run("tail -c 120 /tmp/rg-wine-win16.log")).c_str());

	run_wine_window(env);

	run(env + "timeout 60 $WS -k > /dev/null 2>&1; rm -rf $WINEPREFIX "
		"/tmp/rg-wine-*.log /tmp/rg-wine-*.err");
}


/*!	Batch 14: Flatpak step 1 (unsandboxed). The Renguin switch "flatpak"
	on, "linux --ensure-flatpak" puts Renga's bwrap at /usr/bin/bwrap in
	the Linux root; it then lays out a root of links as Flatpak's calls do
	(a usr-merged runtime as Flatpak's are: the Alpine root's /bin bound at
	/usr/bin, its /lib bound, /bin a relative link to usr/bin, a tmpfs,
	an environment variable, a working directory) and runs a command
	inside it with Renguin's chroot(). The switch is put back afterwards.
	  flatpak.bwrap_installed   the shim is /usr/bin/bwrap
	  flatpak.bwrap_runs        the command ran in the new root: its
	                            environment, working directory and a file
	                            only the new root has
	  flatpak.bwrap_nested      a bind inside another bind's place is
	                            skipped, not made through the first
	                            bind's link: a file in the directory bound
	                            first is still there (the first shim, PR 36,
	                            removed it and left a link in its place)
	  flatpak.switch_off        off again: the shim is gone
	R5 (batch 17): the checks above run with the setting "flatpak_sandbox"
	off (the shim); with it on, the default, Alpine's bubblewrap is
	/usr/bin/bwrap and runs Flatpak's programs sandboxed:
	  flatpak.real_bwrap        /usr/bin/bwrap is not the shim and says
	                            "bubblewrap 0."
	  flatpak.real_bwrap_runs   the shim's command under the real
	                            --unshare-all sandbox (own root, /proc,
	                            /dev, a tmpfs)
	  flatpak.ostree_install, flatpak.ostree_app (below) under it
	  flatpak.runtime_hidden    (review of PR #116) the application sees
	                            neither the session bus nor the Wayland
	                            socket without a grant, and
	                            (fix/xdg-runtime-private) not with
	                            --filesystem=/tmp or /var/tmp either: they
	                            are in /boot/system/var/run/user/<uid>
	  flatpak.sandboxed_app     the test application cannot read a file
	                            in the home without a permission, and can
	                            with --filesystem=home
	R5 PR B:
	  flatpak.dbus_proxy        xdg-dbus-proxy on a session bus with an
	                            echo service: answered directly, refused
	                            through --filter, answered with --talk
	  flatpak.session_bus       with a session bus, the sandboxed
	                            application's bus is Flatpak's proxy socket
	                            (/run/flatpak/bus)
	While the switch is on, the test application from the Flatpak layer
	(root/build-flatpak-root.sh: Alpine's flatpak and ostree, and a local
	OSTree repository built on the build host) is installed with the
	root's flatpak and run through it (run_flatpak_ostree_checks(); R5:
	through Alpine's bwrap).
*/
//! Whether \a path exists and contains \a text (no grep on minimum images).
static bool
file_has(const std::string& path, const char* text)
{
	FILE* file = fopen(path.c_str(), "r");
	if (file == NULL)
		return false;
	std::string content;
	char buffer[4096];
	size_t length;
	while ((length = fread(buffer, 1, sizeof(buffer), file)) > 0)
		content.append(buffer, length);
	fclose(file);
	return content.find(text) != std::string::npos;
}


/*!	Batch 14, Flatpak step 1 part 2: a real Flatpak install without a
	network. The Linux root's flatpak (Alpine's) adds the layer's local
	repository /opt/renguin-data/flatpak/repo as a remote, installs
	org.renga.Hello from it (with its runtime org.renga.TestPlatform: a
	static busybox and an ldconfig), and runs it; "flatpak run" starts it
	through Renga's bwrap, which binds the runtime at /usr and the
	application at /app by descriptor. Flatpak's user installation is a
	directory of its own under ~/.cache, removed before and after. Its
	repository may fill the disk down to 16 MB free: Flatpak's default for a
	new repository (500 MB) is more than harness images keep free.
	  flatpak.ostree_install    install exits 0 and "flatpak list" has the
	                            application and its runtime
	  flatpak.ostree_app        the program ran inside Flatpak's layout:
	                            its Flatpak ID, /app, the runtime's
	                            /usr/bin/sh, /.flatpak-info, its argument
	The session bus and the document portal are left out
	(--no-session-bus, --no-documents-portal): Flatpak would put
	xdg-dbus-proxy between the program and Renga's bus, which the layer
	does not have yet (design note, "Step 1, part 2").
*/
static const char* kFlatpakRepo = "/opt/renguin-data/flatpak/repo";
static const char* kFlatpakUserDir = "/boot/home/.cache/renguin-flatpak-test";


//! The last \a size bytes of \a text on one line (errors come last).
static std::string
last_line(std::string text, size_t size = 300)
{
	if (text.size() > size)
		text = text.substr(text.size() - size);
	for (size_t i = 0; i < text.size(); i++) {
		if (text[i] == '\n')
			text[i] = '|';
	}
	return text;
}


static void
run_flatpak_ostree_checks()
{
	std::string repo = std::string(kRoot) + kFlatpakRepo;
	std::string flatpak = std::string(kRoot) + "/usr/bin/flatpak";
	if (access((repo + "/summary").c_str(), F_OK) != 0
		|| access(flatpak.c_str(), X_OK) != 0) {
		report("flatpak.ostree_install", false, "the Flatpak layer is "
			"missing: %s %s", access(flatpak.c_str(), X_OK) == 0
				? "flatpak present," : "no flatpak,",
			access((repo + "/summary").c_str(), F_OK) == 0
				? "repository present" : "no repository");
		return;
	}

	const std::string userDir = kFlatpakUserDir;
	run("rm -rf " + userDir);
	std::string prefix = "cd /tmp && timeout 300 /bin/linux /bin/sh -c '"
		"export FLATPAK_USER_DIR=" + userDir + "; mkdir -p "
		"\"$XDG_RUNTIME_DIR\"; ";
	std::string install = run(prefix
		+ "flatpak --user remote-add --no-gpg-verify renga-test "
		+ kFlatpakRepo + " && ostree --repo=" + userDir + "/repo config set "
		"core.min-free-space-size 16MB && "
		"flatpak --user install --noninteractive -y "
		"renga-test org.renga.Hello; echo install-status=$?' 2>&1");
	std::string list = run(prefix
		+ "flatpak --user list --columns=application' 2>&1");
	report("flatpak.ostree_install",
		install.find("install-status=0") != std::string::npos
			&& list.find("org.renga.Hello") != std::string::npos
			&& list.find("org.renga.TestPlatform") != std::string::npos,
		"install: %s; list: %s", last_line(install, 360).c_str(),
		one_line(list).c_str());

	std::string output = run(prefix
		+ "flatpak --user run --no-session-bus --no-a11y-bus "
		"--no-documents-portal org.renga.Hello renga; "
		"echo run-status=$?' 2>&1");
	// Flatpak's per-application directories are made in Haiku's home, not
	// in a /boot of the Linux root's own (batch 14, path.cpp)
	bool noRootBoot = access((std::string(kRoot) + "/boot").c_str(), F_OK)
		!= 0;
	report("flatpak.ostree_app", noRootBoot
		&& output.find("FLATPAK_ID=org.renga.Hello") != std::string::npos
			&& output.find("app=yes runtime=yes info=[Application]")
				!= std::string::npos
			&& output.find("arg 1=renga") != std::string::npos
			&& output.find("run-status=0") != std::string::npos,
		"%s%s", noRootBoot ? "" : "the Linux root has a /boot; ",
		last_line(output, 480).c_str());
	// R5: the sandbox. A file in the home is not the application's without
	// a permission for it (Flatpak binds only ~/.var/app/<id> of the home),
	// and is with --filesystem=home.
	const char* kSecret = "/boot/home/renga-flatpak-secret.txt";
	run(std::string("echo renga-secret-text > ") + kSecret);
	std::string denied = run(prefix
		+ "flatpak --user run --no-session-bus --no-a11y-bus "
		"--no-documents-portal --command=sh org.renga.Hello -c "
		"\"cat " + kSecret + "; echo inner-status=\\$?\"; "
		"echo run-status=$?' 2>&1");
	std::string allowed = run(prefix
		+ "flatpak --user run --no-session-bus --no-a11y-bus "
		"--no-documents-portal --filesystem=home --command=sh "
		"org.renga.Hello -c \"cat " + kSecret + "; echo inner-status="
		"\\$?\"; echo run-status=$?' 2>&1");
	run(std::string("rm -f ") + kSecret);
	report("flatpak.sandboxed_app",
		denied.find("renga-secret-text") == std::string::npos
			&& denied.find("inner-status=0") == std::string::npos
			&& denied.find("inner-status=") != std::string::npos
			&& allowed.find("renga-secret-text") != std::string::npos
			&& allowed.find("inner-status=0") != std::string::npos,
		"no permission: %s; --filesystem=home: %s",
		last_line(denied, 240).c_str(), last_line(allowed, 240).c_str());

	// review of PR #116, finding 2: Renga's real session bus (also the
	// system bus) and Wayland socket: an application without a grant of
	// them sees neither (its /tmp and /run/user are its own).
	// fix/xdg-runtime-private: they are in the user's own
	// /boot/system/var/run/user/<uid> now, not in the shared /tmp, so a
	// /tmp (or /var/tmp) grant no longer reaches them either (before, with
	// /tmp/xdg-runtime, --filesystem=/tmp saw both). Stand-ins are made
	// only where there is nothing, and removed afterwards.
	std::string made = run(prefix + "for f in bus wayland-0; do "
		"[ -e $XDG_RUNTIME_DIR/$f ] || { echo probe > $XDG_RUNTIME_DIR/$f "
		"&& echo made=$f; }; done' 2>&1");
	// fix/xdg-runtime-private: the real directory is
	// /boot/system/var/run/user/<uid>; the old shared one is probed too
	std::string probeText = "for f in " + runtime_dir() + "/bus "
		+ runtime_dir() + "/wayland-0 /tmp/xdg-runtime/bus "
		"/tmp/xdg-runtime/wayland-0 /var/tmp/xdg-runtime/bus "
		"/var/tmp/xdg-runtime/wayland-0 /run/user/*/bus /run/user/*/wayland-0; "
		"do [ -e \\$f ] && echo seen=\\$f; done; echo inner-done";
	const char* kProbe = probeText.c_str();
	std::string hidden = run(prefix
		+ "flatpak --user run --no-session-bus --no-a11y-bus "
		"--no-documents-portal --command=sh org.renga.Hello -c \"" + kProbe
		+ "\"; echo run-status=$?' 2>&1");
	std::string shared = run(prefix
		+ "flatpak --user run --no-session-bus --no-a11y-bus "
		"--no-documents-portal --filesystem=/tmp --command=sh "
		"org.renga.Hello -c \"" + kProbe + "\"; echo run-status=$?' 2>&1");
	// round 2 (finding A): /var/tmp in the Linux root is a link to the
	// shared /tmp. Flatpak 1.16.6 gives the application a /var/tmp of its
	// own even with this grant (QEMU: nothing seen); what it sees is
	// recorded, not required, and the Manager marks the grant either way
	std::string varTmp = run(prefix
		+ "flatpak --user run --no-session-bus --no-a11y-bus "
		"--no-documents-portal --filesystem=/var/tmp --command=sh "
		"org.renga.Hello -c \"" + kProbe + "\"; echo run-status=$?' 2>&1");
	if (made.find("made=bus") != std::string::npos)
		run(prefix + "rm -f $XDG_RUNTIME_DIR/bus' 2>&1");
	if (made.find("made=wayland-0") != std::string::npos)
		run(prefix + "rm -f $XDG_RUNTIME_DIR/wayland-0' 2>&1");
	report("flatpak.runtime_hidden",
		hidden.find("inner-done") != std::string::npos
			&& hidden.find("seen=") == std::string::npos
			// fix/xdg-runtime-private: /tmp no longer holds them
			&& shared.find("inner-done") != std::string::npos
			&& shared.find("seen=") == std::string::npos
			&& varTmp.find("inner-done") != std::string::npos
			&& varTmp.find("seen=") == std::string::npos,
		"no grant: %s; --filesystem=/tmp: %s; --filesystem=/var/tmp: %s",
		last_line(hidden, 240).c_str(), last_line(shared, 240).c_str(),
		last_line(varTmp, 240).c_str());

	// R5 PR B: with a session bus, Flatpak puts xdg-dbus-proxy between it
	// and the application: the application's bus is the proxy's socket
	std::string bus = run(prefix
		+ "dbus-daemon --session --address=unix:path=/tmp/rg-fp-bus "
		"--fork --print-pid > /tmp/rg-fp-bus.pid; "
		"DBUS_SESSION_BUS_ADDRESS=unix:path=/tmp/rg-fp-bus "
		"flatpak --user run --no-a11y-bus --no-documents-portal "
		"--command=sh org.renga.Hello -c \"echo bus=\\$DBUS_SESSION_BUS_"
		"ADDRESS; [ -S /run/flatpak/bus ] && echo proxied-socket\"; "
		"echo run-status=$?; kill $(cat /tmp/rg-fp-bus.pid) 2>/dev/null; "
		"rm -f /tmp/rg-fp-bus /tmp/rg-fp-bus.pid' 2>&1");
	report("flatpak.session_bus",
		bus.find("bus=unix:path=/run/flatpak/bus") != std::string::npos
			&& bus.find("proxied-socket") != std::string::npos
			&& bus.find("run-status=0") != std::string::npos,
		"%s", last_line(bus, 400).c_str());

	// and the per-application directory "flatpak run" made in the home
	run("rm -rf " + userDir + " /boot/home/.var/app/org.renga.Hello");
}


/*!	R5 PR B: xdg-dbus-proxy (the layer's, Alpine's) on a session bus of
	its own with an echo service (dbus-test-tool): reached directly, through
	a proxy that filters with no permission for it (refused), and through
	one with --talk for it (answered).
*/
static void
run_flatpak_dbus_proxy_check()
{
	if (access((std::string(kRoot) + "/usr/bin/xdg-dbus-proxy").c_str(), X_OK)
			!= 0) {
		report("flatpak.dbus_proxy", false, "no xdg-dbus-proxy in the layer");
		return;
	}
	std::string output = run("cd /tmp && timeout 120 /bin/linux /bin/sh -c '"
		"B=/tmp/rg-dbus; rm -rf $B; mkdir -p $B; "
		"dbus-daemon --session --address=unix:path=$B/bus --fork "
		"--print-pid > $B/daemon.pid || echo daemon-failed; "
		"export DBUS_SESSION_BUS_ADDRESS=unix:path=$B/bus; "
		"dbus-test-tool echo --name=org.renga.Echo > /dev/null 2>&1 & E=$!; "
		"xdg-dbus-proxy $DBUS_SESSION_BUS_ADDRESS $B/filtered --filter & P1=$!; "
		"xdg-dbus-proxy $DBUS_SESSION_BUS_ADDRESS $B/talk --filter "
		"--talk=org.renga.Echo & P2=$!; "
		"for i in 1 2 3 4 5 6 7 8 9 10; do [ -S $B/filtered ] && [ -S $B/talk ]"
		" && break; sleep 1; done; sleep 1; "
		"call() { dbus-send --bus=unix:path=$1 --print-reply --type=method_call "
		"--dest=org.renga.Echo /org/renga/Echo org.renga.Echo.Ping > $B/out "
		"2>&1; echo \"$2=$? $(head -n 1 $B/out | head -c 160)\"; }; "
		"call $B/bus direct; call $B/filtered filtered; call $B/talk talk; "
		"kill $E $P1 $P2 $(cat $B/daemon.pid) 2>/dev/null; rm -rf $B' 2>&1");
	bool direct = output.find("direct=0 method return") != std::string::npos;
	bool filtered = output.find("filtered=0") == std::string::npos
		&& output.find("filtered=") != std::string::npos;
	bool talk = output.find("talk=0 method return") != std::string::npos;
	report("flatpak.dbus_proxy", direct && filtered && talk,
		"direct %s, filtered %s, --talk %s: %s", direct ? "answered" : "not",
		filtered ? "refused" : "not refused", talk ? "answered" : "not",
		one_line(output).c_str());
}


//! flatpak.bwrap_nested (see run_flatpak_checks()).
static void
run_flatpak_nested_check()
{
	// Flatpak binds places inside other binds (extensions under /usr/lib,
	// its per-app /tmp); the first shim made those through the first
	// bind's link, in the bound directory itself.
	const std::string nestedDir = "/boot/home/.cache/renguin-bwrap-nested";
	run("rm -rf " + nestedDir + "; mkdir -p " + nestedDir + " && echo keep > "
		+ nestedDir + "/canary");
	std::string nested = run("cd /tmp && timeout 60 /bin/linux /bin/sh -c '"
		"RENGUIN_BWRAP_QUIET=1 RENGUIN_BWRAP_DRY_RUN=1 bwrap --ro-bind "
		+ nestedDir + " /usr --ro-bind /etc /usr/canary --tmpfs /usr/made "
		"--chmod 0600 /usr --file 0 /usr/written -- /bin/true' 2>&1 "
		"</dev/null");
	struct stat canary;
	bool kept = lstat((nestedDir + "/canary").c_str(), &canary) == 0
		&& S_ISREG(canary.st_mode)
		&& file_has(nestedDir + "/canary", "keep");
	bool untouched = access((nestedDir + "/made").c_str(), F_OK) != 0
		&& access((nestedDir + "/written").c_str(), F_OK) != 0;
	report("flatpak.bwrap_nested", kept && untouched
			&& nested.find("/usr/canary is inside another bind; skipped")
				!= std::string::npos,
		"canary %s, %s; %s", kept ? "kept" : "replaced or gone",
		untouched ? "nothing made through the link" : "made through the link",
		one_line(nested).c_str());
	run("chmod 755 " + nestedDir + "; rm -rf " + nestedDir);
}


static void
run_flatpak_checks()
{
	if (access("/boot/system/bin/linux", X_OK) != 0
		|| access((std::string(kRoot) + "/bin/busybox").c_str(), F_OK)
			!= 0) {
		printf("CE-INFO renguin: no linux command or busybox root; "
			"flatpak.* not checked\n");
		fflush(stdout);
		return;
	}
	BPath settings;
	find_directory(B_USER_SETTINGS_DIRECTORY, &settings, true);
	std::string dir = std::string(settings.Path()) + "/Renguin";
	std::string path = dir + "/settings";
	std::string previous = run("cat '" + path + "' 2>/dev/null");
	mkdir(dir.c_str(), 0755);
	FILE* file = fopen(path.c_str(), "w");
	if (file != NULL) {
		// first the shim (R5: the sandbox off)
		fprintf(file, "%s\nflatpak true\nflatpak_sandbox false\n",
			previous.c_str());
		fclose(file);
	}
	run("/boot/system/bin/linux --ensure-flatpak 2>&1");
	const std::string bwrapPath = std::string(kRoot) + "/usr/bin/bwrap";
	report("flatpak.bwrap_installed", file_has(bwrapPath, "bwrap for Renguin"),
		"/usr/bin/bwrap is Renga's: %s",
		access(bwrapPath.c_str(), X_OK) == 0 ? "executable" : "missing");

	std::string output = run("cd /tmp && timeout 60 /bin/linux /bin/sh -c '"
		"RENGUIN_BWRAP_QUIET=1 bwrap --ro-bind /bin /usr/bin "
		"--ro-bind /lib /lib --symlink usr/bin /bin --tmpfs /work --setenv RG_FLATPAK inside "
		"--chdir /work --unshare-all --die-with-parent -- /bin/sh -c "
		"\"echo env=\\$RG_FLATPAK; pwd; [ -d /work ] && [ -e /usr/bin/sh ] "
		"&& [ ! -e /etc/apk ] && echo own-root\"' 2>&1");
	report("flatpak.bwrap_runs", output.find("env=inside") != std::string::npos
			&& output.find("/work") != std::string::npos
			&& output.find("own-root") != std::string::npos,
		"%s", one_line(output).c_str());

	run_flatpak_nested_check();

	// R5: the sandbox (the default): Alpine's bubblewrap
	file = fopen(path.c_str(), "w");
	if (file != NULL) {
		fprintf(file, "%s\nflatpak true\n", previous.c_str());
		fclose(file);
	}
	run("/boot/system/bin/linux --ensure-flatpak 2>&1");
	std::string version = run("cd /tmp && timeout 60 /bin/linux /bin/sh -c "
		"'bwrap --version' 2>&1");
	report("flatpak.real_bwrap", !file_has(bwrapPath, "bwrap for Renguin")
			&& version.find("bubblewrap 0.") != std::string::npos,
		"/usr/bin/bwrap %s: %s", file_has(bwrapPath, "bwrap for Renguin")
			? "is the shim" : "is not the shim", one_line(version).c_str());
	output = run("cd /tmp && timeout 60 /bin/linux /bin/sh -c '"
		"bwrap --ro-bind /bin /usr/bin --ro-bind /lib /lib --symlink usr/bin "
		"/bin --tmpfs /work --proc /proc --dev /dev --setenv RG_FLATPAK inside "
		"--chdir /work --unshare-all --die-with-parent -- /bin/sh -c "
		"\"echo env=\\$RG_FLATPAK; pwd; [ -d /work ] && [ -e /usr/bin/sh ] "
		"&& [ ! -e /etc/apk ] && [ -d /proc/self ] && echo own-root\"' "
		"2>&1");
	run_flatpak_dbus_proxy_check();
	report("flatpak.real_bwrap_runs",
		output.find("env=inside") != std::string::npos
			&& output.find("/work") != std::string::npos
			&& output.find("own-root") != std::string::npos,
		"%s", one_line(output).c_str());
	run_flatpak_ostree_checks();

	file = fopen(path.c_str(), "w");
	if (file != NULL) {
		fputs(previous.c_str(), file);
		fclose(file);
	}
	if (previous.empty())
		unlink(path.c_str());
	run("/boot/system/bin/linux --ensure-flatpak 2>&1");
	report("flatpak.switch_off", !file_has(bwrapPath, "bwrap for Renguin"),
		"after switching off: /usr/bin/bwrap %s",
		access(bwrapPath.c_str(), F_OK) == 0 ? "is there" : "is gone");
}


/*!	The application ladder (roadmap F-27), rungs 1-3, in images whose
	Linux root carries them (the Chromium root, ce-test.py
	--linux-chromium): bash, git, python3, curl and apk.
	  ladder.bash    a bash script with a pipe and arithmetic
	  ladder.git     git init, add, commit, log and status in /tmp
	  ladder.python  python3 with json, hashlib and sqlite3
	  ladder.curl    curl fetches a page from python3's http.server on
	                 127.0.0.1 (both Linux programs, Renguin's sockets)
	  ladder.apk     apk-tools answers about the root's packages
*/
static void
run_ladder_checks()
{
	if (access((std::string(kRoot) + "/bin/bash").c_str(), F_OK) != 0) {
		printf("CE-INFO renguin: no bash in the Linux root (the ladder comes "
			"with ce-test.py --linux-chromium); ladder.* not checked\n");
		fflush(stdout);
		return;
	}
	std::string output = run("timeout 60 /bin/linux bash -c 'n=0; "
		"for i in 1 2 3 4; do n=$((n + i)); done; "
		"echo \"bash ${BASH_VERSINFO[0]} sum $n $(printf a\\\\nb | wc -l)\"' "
		"2>&1");
	report("ladder.bash", output.find("bash 5 sum 10 1") != std::string::npos,
		"%s", one_line(output).c_str());

	output = run("timeout 120 /bin/linux sh -c 'cd /tmp && rm -rf rg-git && "
		"mkdir rg-git && cd rg-git && git init -q && "
		"git config user.email ce@renga.invalid && git config user.name CE && "
		"echo hello > file && git add file && git commit -qm first && "
		"echo \"commits $(git log --oneline | wc -l) "
		"changes $(git status --porcelain | wc -l)\"' 2>&1; "
		"rm -rf /tmp/rg-git");
	report("ladder.git", output.find("commits 1 changes 0")
			!= std::string::npos, "%s", one_line(output).c_str());

	output = run("timeout 120 /bin/linux python3 -c 'import json, hashlib, "
		"sqlite3; c = sqlite3.connect(\":memory:\"); "
		"c.execute(\"create table t (x)\"); "
		"c.execute(\"insert into t values (42)\"); "
		"print(json.dumps({\"sha\": hashlib.sha256(b\"renga\").hexdigest()"
		"[:8], \"row\": c.execute(\"select x from t\").fetchone()[0]}))' "
		"2>&1");
	report("ladder.python", output.find("\"row\": 42") != std::string::npos
			&& output.find("\"sha\": \"") != std::string::npos,
		"%s", one_line(output).c_str());

	output = run("rm -rf /tmp/rg-www && mkdir -p /tmp/rg-www && "
		"echo renguin-ladder-page > /tmp/rg-www/index.html && "
		"timeout 120 /bin/linux sh -c '(python3 -m http.server 8099 "
		"--bind 127.0.0.1 --directory /tmp/rg-www >/dev/null 2>&1 &) ; "
		"for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do "
		"curl -s http://127.0.0.1:8099/index.html && break; sleep 2; done; "
		"pkill -f \"http.server 8099\"' 2>&1; rm -rf /tmp/rg-www");
	report("ladder.curl", output.find("renguin-ladder-page")
			!= std::string::npos, "%s", one_line(output).c_str());

	output = run("timeout 60 /bin/linux sh -c 'apk --version; "
		"apk info -e busybox' 2>&1");
	report("ladder.apk", output.find("apk-tools") != std::string::npos
			&& output.find("busybox") != std::string::npos,
		"%s", one_line(output).c_str());
}


/*!	Chromium R-8: which programs Renguin claims, and debuggers.
	- brand.native_ifunc: a native program built by clang and ld.lld with
	  an IFUNC and EI_OSABI 3 runs natively;
	- brand.native_gnu: a copy of a native program with EI_OSABI set to 3
	  runs natively;
	- brand.static_linux: the static glibc programs (IFUNCs inside, EI_OSABI
	  3, libc static and libc-pie static-pie) are still Linux programs
	  (they ran above; checked here that they carry the brand);
	- brand.debugger_fault: a debugger installed on a Linux team is told of
	  its fault (B_DEBUGGER_MESSAGE_EXCEPTION_OCCURRED).
*/
static int
elf_osabi(const char* path)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -1;
	unsigned char ident[8];
	ssize_t bytes = read(fd, ident, sizeof(ident));
	close(fd);
	return bytes == sizeof(ident) ? ident[7] : -1;
}


static void
run_brand_checks()
{
	std::string ifuncPath = std::string(kWork) + "/renguin_ifunc_native";
	const char* ifunc = ifuncPath.c_str();
	if (access(ifunc, F_OK) == 0) {
		std::string output = run(std::string(ifunc) + " 2>&1; echo rc=$?");
		report("brand.native_ifunc", output == "ifunc 42\nrc=0\n",
			"EI_OSABI %d, output [%s]", elf_osabi(ifunc),
			one_line(output).c_str());
	} else {
		printf("CE-INFO renguin: no %s (no clang/ld.lld on the build host); "
			"brand.native_ifunc not checked\n", ifunc);
	}

	std::string copy = "/tmp/renguin-gnu-echo";
	run("cp /bin/echo " + copy);
	int fd = open(copy.c_str(), O_WRONLY);
	bool patched = false;
	if (fd >= 0) {
		unsigned char gnu = 3;
		patched = pwrite(fd, &gnu, 1, 7) == 1;
		close(fd);
	}
	std::string output = run(copy + " native 2>&1; echo rc=$?");
	report("brand.native_gnu", patched && elf_osabi(copy.c_str()) == 3
			&& output == "native\nrc=0\n",
		"copy of /bin/echo with EI_OSABI %d: output [%s]",
		elf_osabi(copy.c_str()), one_line(output).c_str());
	unlink(copy.c_str());

	std::string libc = std::string(kWork) + "/libc";
	std::string libcPie = std::string(kWork) + "/libc-pie";
	report("brand.static_linux", elf_osabi(libc.c_str()) == 3
			&& elf_osabi(libcPie.c_str()) == 3,
		"libc EI_OSABI %d, libc-pie EI_OSABI %d (both ran as Linux "
		"programs above)", elf_osabi(libc.c_str()),
		elf_osabi(libcPie.c_str()));

	// a debugger on a Linux team hears of its fault
	std::string segv = std::string(kWork) + "/segv";
	const char* args[] = { segv.c_str(), NULL };
	thread_id thread = load_image(1, args, (const char**)environ);
	bool told = false;
	int32 lastCode = -1;
	if (thread >= 0) {
		port_id port = create_port(10, "renguin debugger");
		port_id nub = install_team_debugger(thread, port);
		resume_thread(thread);
		bigtime_t end = system_time() + 10000000;
		while (nub >= 0 && !told && system_time() < end) {
			debug_debugger_message_data message;
			int32 code;
			ssize_t bytes = read_port_etc(port, &code, &message,
				sizeof(message), B_RELATIVE_TIMEOUT, end - system_time());
			if (bytes < 0)
				break;
			lastCode = code;
			if (code == B_DEBUGGER_MESSAGE_EXCEPTION_OCCURRED
				&& message.exception_occurred.exception
					== B_SEGMENT_VIOLATION) {
				told = true;
			} else if (code == B_DEBUGGER_MESSAGE_TEAM_DELETED)
				break;
		}
		kill_team(thread);
		if (nub >= 0)
			remove_team_debugger(thread);
		delete_port(port);
	}
	report("brand.debugger_fault", told, "load_image %" B_PRId32 ", %s "
		"(last message %" B_PRId32 ")", thread,
		told ? "segment violation reported" : "no exception message",
		lastCode);
}


// #pragma mark - ia32 entries from native code (batch 17, roadmap R13a)


extern "C" char renguin_ia32_int80_insn[];
static char* sIa32Area;
static volatile int sIa32Result;
static volatile int sIa32Signal;


static int
in_child(void (*function)())
{
	fflush(stdout);
	pid_t child = fork();
	if (child < 0)
		return -1;
	if (child == 0) {
		function();
		_exit(0);
	}
	int status;
	while (waitpid(child, &status, 0) < 0) {
		if (errno != EINTR)
			return -1;
	}
	return status;
}


static void
install_fault_handler(void (*handler)(int, siginfo_t*, void*))
{
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = handler;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGSEGV, &action, NULL);
	sigaction(SIGBUS, &action, NULL);
	sigaction(SIGILL, &action, NULL);
}


static unsigned short
current_cs()
{
	unsigned short cs;
	asm volatile("mov %%cs, %0" : "=r"(cs));
	return cs;
}


static void
int80_handler(int, siginfo_t* info, void*)
{
	_exit(info->si_addr == (void*)renguin_ia32_int80_insn ? 60 : 10);
}


static void
int80_child()
{
	install_fault_handler(int80_handler);
	// Haiku's exit_team(77) (SYSCALL_EXIT_TEAM, 62), in case it ran
	asm volatile(".globl renguin_ia32_int80_insn\n"
		"renguin_ia32_int80_insn:\n\tint $0x80"
		: : "a"(62), "D"(77), "b"(77) : "memory");
	_exit(3);
}


static void
syscall32_handler(int signal, siginfo_t* info, void* _context)
{
	ucontext_t* context = (ucontext_t*)_context;
	sIa32Signal = signal;
	unsigned short savedCs = context->uc_mcontext.fpu.fp_fxsave.cs;
	if (info->si_addr != (void*)sIa32Area
		|| context->uc_mcontext.rip != (unsigned long)sIa32Area)
		sIa32Result = 11;
	else if (current_cs() != savedCs + 16)
		sIa32Result = 12;
	else
		sIa32Result = 60;
	// resume after the two-byte instruction, in the 32-bit code
	context->uc_mcontext.rip += 2;
}


/*!	Runs, in an area below 4 GiB: SYSCALL (0F 05) and a 32-bit far return
	(CB) as 32-bit code, then 64-bit code that jumps back here.
*/
static void
syscall32_child()
{
	install_fault_handler(syscall32_handler);
	area_id area = -1;
	for (addr_t base = 0x20000000; area < 0 && base < 0xf0000000;
			base += 0x10000000) {
		void* address = (void*)base;
		area = create_area("ia32 probe", &address, B_EXACT_ADDRESS,
			64 * 1024, B_NO_LOCK,
			B_READ_AREA | B_WRITE_AREA | B_EXECUTE_AREA);
		if (area >= 0)
			sIa32Area = (char*)address;
	}
	if (area < 0)
		_exit(7);

	extern char renguin_ia32_back[];
	uint8 code[] = {
		0x0f, 0x05,		// 0: syscall
		0xcb,			// 2: lret (32-bit)
		0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
		0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0,	// 16: movabs $back, %rax
		0xff, 0xe0							// jmp *%rax
	};
	addr_t back = (addr_t)renguin_ia32_back;
	memcpy(code + 18, &back, sizeof(back));
	memcpy(sIa32Area, code, sizeof(code));

	unsigned short cs = current_cs();
	uint32* stack = (uint32*)(sIa32Area + 64 * 1024 - 64);
	stack[4] = (uint32)(addr_t)(sIa32Area + 16);	// lret: eip,
	stack[5] = cs;									// 64-bit cs
	uint64* frame = (uint64*)(stack + 0);
	frame[0] = (addr_t)sIa32Area;					// lretq: rip,
	frame[1] = cs - 16;								// 32-bit cs
	sIa32Result = 0;
	asm volatile(
		"push %%rbx\n\tpush %%rbp\n"
		"mov %%rsp, %%r12\n"
		"mov %0, %%rsp\n"
		"mov $62, %%eax\n\tmov $77, %%ebx\n\tmov $77, %%edi\n"
		"lretq\n"
		".globl renguin_ia32_back\nrenguin_ia32_back:\n"
		"mov %%r12, %%rsp\n"
		"pop %%rbp\n\tpop %%rbx\n"
		: : "r"(frame) : "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9",
			"r10", "r11", "r12", "memory");
	// 61: SIGBUS, the kernel's CSTAR stub; 71: SIGILL, the CPU raised #UD
	// (Intel), the stub was not exercised
	_exit(sIa32Result == 60 && current_cs() == cs
			? (sIa32Signal == SIGILL ? 71 : sIa32Signal == SIGBUS ? 61 : 8)
		: sIa32Result == 0 ? 5 : sIa32Result);
}


static void
forge_handler(int, siginfo_t*, void* _context)
{
	ucontext_t* context = (ucontext_t*)_context;
	context->uc_mcontext.fpu.fp_fxsave.cs = 0x08;	// the kernel's code
	context->uc_mcontext.fpu.fp_fxsave.ss = 0x10;	// and data segments
}


static void
sigreturn_cs_child()
{
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = forge_handler;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGUSR1, &action, NULL);
	unsigned short cs = current_cs();
	raise(SIGUSR1);
	_exit(current_cs() == cs ? 62 : 6);
}


// Signal contexts and debugger states the kernel must not load as they are
// (Renga, roadmap R13a): before, each made IRET or FXRSTOR/XRSTOR fault in
// ring 0, a kernel panic.

static int sForgeKind;
enum {
	FORGE_RIP = 1,		// a non-canonical instruction pointer
	FORGE_MXCSR,		// MXCSR with reserved bits set
	FORGE_XSTATE		// an XSAVE header with every bit set
};


static void
forge_state_handler(int, siginfo_t*, void* _context)
{
	ucontext_t* context = (ucontext_t*)_context;
	switch (sForgeKind) {
		case FORGE_RIP:
			context->uc_mcontext.rip = 0x8000000000001000UL;
			break;
		case FORGE_MXCSR:
			context->uc_mcontext.fpu.fp_fxsave.mxcsr = 0xffffffff;
			break;
		case FORGE_XSTATE:
			memset(&context->uc_mcontext.fpu.fp_xstate, 0xff,
				sizeof(context->uc_mcontext.fpu.fp_xstate));
			break;
	}
}


static void
segv_exit_handler(int, siginfo_t*, void*)
{
	_exit(63);
}


static unsigned int
current_mxcsr()
{
	unsigned int mxcsr;
	asm volatile("stmxcsr %0" : "=m"(mxcsr));
	return mxcsr;
}


static unsigned int
mxcsr_mask()
{
	static uint8 area[512] __attribute__((aligned(16)));
	asm volatile("fxsave64 %0" : "=m"(area));
	unsigned int mask;
	memcpy(&mask, area + 28, sizeof(mask));
	return mask != 0 ? mask : 0xffbf;
}


static void
forge_state_child()
{
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = forge_state_handler;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGUSR1, &action, NULL);
	action.sa_sigaction = segv_exit_handler;
	sigaction(SIGSEGV, &action, NULL);
	raise(SIGUSR1);
	if (sForgeKind == FORGE_RIP)
		_exit(9);		// the forged address was taken as is
	// survived the FPU state: MXCSR holds only bits this CPU has
	// (MXCSR_MASK; AMD's Zen has bit 17, so it is not just the low 16)
	_exit((current_mxcsr() & ~mxcsr_mask()) == 0 ? 64 : 10);
}


static void
forge_rip_child()
{
	sForgeKind = FORGE_RIP;
	forge_state_child();
}


static void
forge_mxcsr_child()
{
	sForgeKind = FORGE_MXCSR;
	forge_state_child();
}


static void
forge_xstate_child()
{
	sForgeKind = FORGE_XSTATE;
	forge_state_child();
}


/*!	A debugger stops a thread that runs in userland, sets a non-canonical
	instruction pointer and FPU state with bad MXCSR bits and XSAVE header,
	and lets it run on. The thread must keep running (exit 66).
*/
static void
debugger_state_check()
{
	pid_t child = fork();
	if (child < 0) {
		report("ia32.native_debugger_state", false, "fork: %s",
			strerror(errno));
		return;
	}
	if (child == 0) {
		bigtime_t end = system_time() + 3000000;
		volatile unsigned long spin = 0;
		while (system_time() < end)
			spin++;
		_exit((current_mxcsr() & ~mxcsr_mask()) == 0 ? 66 : 9);
	}

	port_id port = create_port(10, "ia32 debugger");
	port_id nub = install_team_debugger(child, port);
	bool stopped = false, set = false;
	if (nub >= 0 && debug_thread(child) == B_OK) {
		bigtime_t end = system_time() + 2000000;
		while (!stopped && system_time() < end) {
			debug_debugger_message_data message;
			int32 code;
			if (read_port_etc(port, &code, &message, sizeof(message),
					B_RELATIVE_TIMEOUT, end - system_time()) < 0)
				break;
			stopped = code == B_DEBUGGER_MESSAGE_THREAD_DEBUGGED;
		}
	}
	if (stopped) {
		port_id reply = create_port(1, "ia32 debugger reply");
		debug_nub_get_cpu_state get = { reply, child };
		debug_nub_get_cpu_state_reply state;
		if (write_port(nub, B_DEBUG_MESSAGE_GET_CPU_STATE, &get,
				sizeof(get)) == B_OK) {
			int32 code;
			set = read_port_etc(reply, &code, &state, sizeof(state),
				B_RELATIVE_TIMEOUT, 2000000) >= 0 && state.error == B_OK;
		}
		delete_port(reply);
		if (set) {
			debug_nub_set_cpu_state change;
			change.thread = child;
			change.cpu_state = state.cpu_state;
			change.cpu_state.rip = 0x8000000000001000UL;
			change.cpu_state.extended_registers.fp_fxsave.mxcsr = 0xffffffff;
			memset(&change.cpu_state.extended_registers.fp_xstate, 0xff,
				sizeof(change.cpu_state.extended_registers.fp_xstate));
			write_port(nub, B_DEBUG_MESSAGE_SET_CPU_STATE, &change,
				sizeof(change));
		}
		debug_nub_continue_thread go = { child, B_THREAD_DEBUG_HANDLE_EVENT,
			false };
		write_port(nub, B_DEBUG_MESSAGE_CONTINUE_THREAD, &go, sizeof(go));
	}
	if (nub >= 0)
		remove_team_debugger(child);
	delete_port(port);

	int status = -1;
	while (waitpid(child, &status, 0) < 0 && errno == EINTR)
		;
	report("ia32.native_debugger_state", stopped && set
			&& WIFEXITED(status) && WEXITSTATUS(status) == 66,
		"stopped %d, state set %d, wait status %#x (want exit 66: the bad "
		"instruction pointer ignored, the FPU state made safe)", stopped,
		set, status);
}


// The x87 state a signal handler or a debugger sees and gives back
// (fix/x87-initial-cw). XSAVEC does not write the x87 area of a component in
// its initial state, so a thread's save buffer can keep an older control
// word there with XSTATE_BV bit 0 clear. Since R13a the sanitizer marks x87
// present before XRSTOR, so that stale control word came back. The kernel
// now completes the area from the initial state (bit 0 set) first.
//
// The sequence: a thread loads control word 0x027F and spins; a signal from
// another thread (delivered through an interrupt, with a real saved FPU
// state) saves 0x027F. Then XRSTOR with only x87 requested and XSTATE_BV 0
// puts x87 into its initial state (0x037F, not in use), and a second stop
// (a signal, or a debugger's get/set) sees the buffer: on the old kernel
// 0x027F with bit 0 clear, then loaded back; now 0x037F with bit 0 set.

static volatile int sX87Phase;
static volatile unsigned int sX87ContextControl;
static volatile uint64 sX87ContextBV;
static uint8 sX87InitArea[1024] __attribute__((aligned(64)));


static void
x87_cpuid(uint32 leaf, uint32 subleaf, uint32* regs)
{
	asm volatile("cpuid" : "=a"(regs[0]), "=b"(regs[1]), "=c"(regs[2]),
		"=d"(regs[3]) : "a"(leaf), "c"(subleaf));
}


/*!	Whether the stale-area case can happen on this CPU: OSXSAVE and XSAVEC
	(which the kernel then uses), and XSAVEC skipping x87 in its initial
	state. -1: no XSAVE at all.
*/
static int
x87_cpu_skips_initial_x87()
{
	uint32 regs[4];
	x87_cpuid(1, 0, regs);
	if ((regs[2] & (1u << 27)) == 0)
		return -1;
	x87_cpuid(0xd, 1, regs);
	if ((regs[0] & 2) == 0)
		return 0;		// no XSAVEC: the kernel's XSAVE writes the area
	static uint8 area[4096] __attribute__((aligned(64)));
	unsigned short cw = 0x027F;
	asm volatile("fldcw %0" : : "m"(cw));
	memset(sX87InitArea, 0, sizeof(sX87InitArea));
	asm volatile("xrstor64 %0" : : "m"(sX87InitArea), "a"(1), "d"(0));
	memset(area, 0, sizeof(area));
	asm volatile("xsavec64 %0" : "=m"(area) : "a"(3), "d"(0));
	uint64 bv;
	memcpy(&bv, area + 512, sizeof(bv));
	return (bv & 1) == 0 ? 1 : 0;
}


static void
x87_usr1_handler(int, siginfo_t*, void* _context)
{
	ucontext_t* context = (ucontext_t*)_context;
	if (sX87Phase == 1)
		sX87Phase = 2;
	else if (sX87Phase == 3) {
		sX87ContextControl = context->uc_mcontext.fpu.fp_fxsave.control;
		sX87ContextBV = context->uc_mcontext.fpu.fp_xstate.bv;
		sX87Phase = 4;
	}
}


static bool
x87_wait_phase(int phase, bigtime_t timeout)
{
	bigtime_t end = system_time() + timeout;
	while (sX87Phase < phase) {
		if (system_time() > end)
			return false;
	}
	return true;
}


//! The thread: steps 1-3, then the control word it has (or 0 on a timeout).
static status_t
x87_thread(void* cookie)
{
	bool timed = cookie != NULL;
		// debugger variant: step 3 is a fixed-length spin
	unsigned short cw = 0x027F;
	asm volatile("fldcw %0" : : "m"(cw));
	sX87Phase = 1;
	if (!x87_wait_phase(2, 3000000))
		return 0;
	memset(sX87InitArea, 0, sizeof(sX87InitArea));
	asm volatile("xrstor64 %0" : : "m"(sX87InitArea), "a"(1), "d"(0));
	sX87Phase = 3;
	if (timed) {
		bigtime_t end = system_time() + 2000000;
		while (system_time() < end)
			;
	} else if (!x87_wait_phase(4, 3000000))
		return 0;
	cw = 0;
	asm volatile("fnstcw %0" : "=m"(cw));
	return cw;
}


struct x87_result {
	unsigned int	control_after;
	unsigned int	context_control;
	uint64			context_bv;
	thread_id		thread;
};


/*!	Runs the thread in a forked child. Without \a debugger the child sends
	both signals itself; with it the parent stops the thread during step 3.
	Results go to \a fd.
*/
static void
x87_child(int fd, bool debugger)
{
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = x87_usr1_handler;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGUSR1, &action, NULL);

	x87_result result = {};
	thread_id thread = spawn_thread(x87_thread, "x87 probe",
		B_NORMAL_PRIORITY, debugger ? (void*)1 : NULL);
	result.thread = thread;
	if (thread < 0 || resume_thread(thread) != B_OK)
		_exit(7);
	if (!x87_wait_phase(1, 3000000))
		_exit(8);
	snooze(20000);
	send_signal(thread, SIGUSR1);
	if (!x87_wait_phase(3, 3000000))
		_exit(9);
	if (debugger) {
		write(fd, &result, sizeof(result));
			// the thread's ID: the parent stops it now
	} else {
		snooze(20000);
		send_signal(thread, SIGUSR1);
	}
	status_t controlAfter = 0;
	wait_for_thread(thread, &controlAfter);
	result.control_after = controlAfter;
	result.context_control = sX87ContextControl;
	result.context_bv = sX87ContextBV;
	write(fd, &result, sizeof(result));
	_exit(0);
}


static void
x87_report(const char* name, bool ran, const x87_result& result, int skips,
	const char* what)
{
	char cpu[160];
	if (skips < 0)
		strlcpy(cpu, "no XSAVE on this CPU", sizeof(cpu));
	else if (skips == 0) {
		strlcpy(cpu, "completion not exercised on this CPU (XSAVE writes "
			"the x87 area)", sizeof(cpu));
	} else {
		snprintf(cpu, sizeof(cpu), "completion exercised (XSAVEC skips x87 "
			"in its initial state); %s: control word %#x, XSTATE_BV %#lx",
			what, result.context_control,
			(unsigned long)result.context_bv);
	}
	report(name, ran && result.control_after == 0x037F,
		"control word %#x after the return (want 0x037F); %s",
		result.control_after, cpu);
}


static void
x87_signal_check()
{
	int skips = x87_cpu_skips_initial_x87();
	int fds[2];
	if (pipe(fds) != 0) {
		report("x87.signal_initial_cw", false, "pipe: %s", strerror(errno));
		return;
	}
	fflush(stdout);
	pid_t child = fork();
	if (child == 0) {
		close(fds[0]);
		x87_child(fds[1], false);
	}
	close(fds[1]);
	x87_result result = {};
	bool ran = child >= 0
		&& read(fds[0], &result, sizeof(result)) == sizeof(result);
	close(fds[0]);
	int status = -1;
	while (child >= 0 && waitpid(child, &status, 0) < 0 && errno == EINTR)
		;
	if (!ran) {
		report("x87.signal_initial_cw", false, "the probe did not finish "
			"(wait status %#x)", status);
		return;
	}
	x87_report("x87.signal_initial_cw", ran, result, skips,
		"the second handler's context");
}


static void
x87_debugger_check()
{
	int skips = x87_cpu_skips_initial_x87();
	int fds[2];
	if (pipe(fds) != 0) {
		report("x87.debugger_initial_cw", false, "pipe: %s", strerror(errno));
		return;
	}
	fflush(stdout);
	pid_t child = fork();
	if (child == 0) {
		close(fds[0]);
		x87_child(fds[1], true);
	}
	close(fds[1]);
	x87_result result = {};
	if (child < 0
		|| read(fds[0], &result, sizeof(result)) != sizeof(result)) {
		report("x87.debugger_initial_cw", false, "no probe thread");
		close(fds[0]);
		return;
	}
	thread_id thread = result.thread;
	snooze(50000);

	port_id port = create_port(10, "x87 debugger");
	port_id nub = install_team_debugger(child, port);
	bool stopped = false, set = false;
	unsigned int readControl = 0;
	uint64 readBV = 0;
	if (nub >= 0 && debug_thread(thread) == B_OK) {
		bigtime_t end = system_time() + 1000000;
		while (!stopped && system_time() < end) {
			debug_debugger_message_data message;
			int32 code;
			if (read_port_etc(port, &code, &message, sizeof(message),
					B_RELATIVE_TIMEOUT, end - system_time()) < 0)
				break;
			stopped = code == B_DEBUGGER_MESSAGE_THREAD_DEBUGGED;
		}
	}
	if (stopped) {
		port_id reply = create_port(1, "x87 debugger reply");
		debug_nub_get_cpu_state get = { reply, thread };
		debug_nub_get_cpu_state_reply state;
		if (write_port(nub, B_DEBUG_MESSAGE_GET_CPU_STATE, &get,
				sizeof(get)) == B_OK) {
			int32 code;
			set = read_port_etc(reply, &code, &state, sizeof(state),
				B_RELATIVE_TIMEOUT, 2000000) >= 0 && state.error == B_OK;
		}
		delete_port(reply);
		if (set) {
			readControl = state.cpu_state.extended_registers.fp_fxsave.control;
			readBV = state.cpu_state.extended_registers.fp_xstate.bv;
			debug_nub_set_cpu_state change;
			change.thread = thread;
			change.cpu_state = state.cpu_state;
			write_port(nub, B_DEBUG_MESSAGE_SET_CPU_STATE, &change,
				sizeof(change));
		}
		debug_nub_continue_thread go = { thread, B_THREAD_DEBUG_HANDLE_EVENT,
			false };
		write_port(nub, B_DEBUG_MESSAGE_CONTINUE_THREAD, &go, sizeof(go));
	}
	if (nub >= 0)
		remove_team_debugger(child);
	delete_port(port);

	bool ran = read(fds[0], &result, sizeof(result)) == sizeof(result);
	close(fds[0]);
	int status = -1;
	while (waitpid(child, &status, 0) < 0 && errno == EINTR)
		;
	if (!stopped || !set || !ran) {
		report("x87.debugger_initial_cw", false, "stopped %d, state set %d, "
			"probe finished %d (wait status %#x)", stopped, set, ran, status);
		return;
	}
	result.context_control = readControl;
	result.context_bv = readBV;
	x87_report("x87.debugger_initial_cw", ran, result, skips,
		"the state the debugger read");
}


// fix/native-signal-fpu: the x87 control word and MXCSR are callee-saved
// (SysV ABI), so a native signal handler's return must give the interrupted
// code its own control state: kept when the handler leaves it alone, not
// the handler's live changes, and the context's values when the handler
// edits them (as on Linux). Three deliveries: at a blocking system call's
// return with SA_RESTART (the call goes on after the handler) and without
// (it fails with EINTR), and through an interrupt while the thread spins.

enum {
	FPU_SIGNAL_KEEP,	// the handler leaves the FPU alone
	FPU_SIGNAL_LIVE,	// it loads other control words itself
	FPU_SIGNAL_EDIT		// it changes the context's control words
};

enum {
	FPU_DELIVERY_RESTART,
	FPU_DELIVERY_EINTR,
	FPU_DELIVERY_ASYNC
};

static const unsigned short kFpuProgramCw = 0x0E7F;
	// round toward zero, 53-bit precision, all exceptions masked
static const unsigned int kFpuProgramMxcsr = 0xFFC0;
	// FTZ, round toward zero, all exceptions masked, DAZ
static const unsigned short kFpuEditCw = 0x087F;
	// round up, 24-bit precision
static const unsigned int kFpuEditMxcsr = 0x5F80;
	// round up
static const unsigned short kFpuCwBits = 0x1F3F;
	// the control word's defined bits
static const unsigned int kFpuMxcsrStatus = 0x3F;
	// MXCSR's exception flags: caller-saved, not compared

static volatile int sFpuMode;
static volatile int sFpuHandled;
static volatile unsigned int sFpuContextCw;
static volatile unsigned int sFpuContextMxcsr;
static int sFpuPipe[2];
static pthread_t sFpuTarget;


struct fpu_signal_result {
	unsigned int	cw_after;
	unsigned int	mxcsr_after;
	unsigned int	context_cw;
	unsigned int	context_mxcsr;
	int				handled;
	int				read_result;
	int				read_errno;
};


static void
fpu_signal_handler(int, siginfo_t*, void* _context)
{
	ucontext_t* context = (ucontext_t*)_context;
	sFpuContextCw = context->uc_mcontext.fpu.fp_fxsave.control;
	sFpuContextMxcsr = context->uc_mcontext.fpu.fp_fxsave.mxcsr;
	if (sFpuMode == FPU_SIGNAL_LIVE) {
		unsigned short cw = 0x037F;
		unsigned int mxcsr = 0x1F80;
		asm volatile("fldcw %0" : : "m"(cw));
		asm volatile("ldmxcsr %0" : : "m"(mxcsr));
	} else if (sFpuMode == FPU_SIGNAL_EDIT) {
		context->uc_mcontext.fpu.fp_fxsave.control = kFpuEditCw;
		context->uc_mcontext.fpu.fp_fxsave.mxcsr = kFpuEditMxcsr;
	}
	sFpuHandled = 1;
}


//! The other thread: signals the target, then (for a read) writes a byte.
static void*
fpu_signal_sender(void* cookie)
{
	bool write = cookie != NULL;
	usleep(150000);
	pthread_kill(sFpuTarget, SIGUSR2);
	if (write) {
		usleep(150000);
		char byte = 1;
		::write(sFpuPipe[1], &byte, 1);
	}
	return NULL;
}


static void
fpu_signal_child(int fd, int mode, int delivery)
{
	sFpuMode = mode;
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = fpu_signal_handler;
	action.sa_flags = SA_SIGINFO
		| (delivery == FPU_DELIVERY_RESTART ? SA_RESTART : 0);
	sigaction(SIGUSR2, &action, NULL);
	if (pipe(sFpuPipe) != 0)
		_exit(7);
	sFpuTarget = pthread_self();

	pthread_t sender;
	if (pthread_create(&sender, NULL, fpu_signal_sender,
			delivery == FPU_DELIVERY_ASYNC ? NULL : (void*)1) != 0)
		_exit(8);

	fpu_signal_result result = {};
	unsigned short cw = kFpuProgramCw;
	unsigned int mxcsr = kFpuProgramMxcsr & mxcsr_mask();
	asm volatile("fldcw %0" : : "m"(cw));
	asm volatile("ldmxcsr %0" : : "m"(mxcsr));
	if (delivery == FPU_DELIVERY_ASYNC) {
		// no system call until the handler ran: it comes in an interrupt
		// (system_time() reads the TSC in userland)
		bigtime_t end = system_time() + 5000000;
		while (!sFpuHandled && system_time() < end)
			asm volatile("pause");
	} else {
		char byte;
		result.read_result = read(sFpuPipe[0], &byte, 1);
		result.read_errno = result.read_result < 0 ? errno : 0;
	}
	unsigned short cwAfter = 0;
	unsigned int mxcsrAfter = 0;
	asm volatile("fnstcw %0" : "=m"(cwAfter));
	asm volatile("stmxcsr %0" : "=m"(mxcsrAfter));
	result.cw_after = cwAfter;
	result.mxcsr_after = mxcsrAfter;
	result.context_cw = sFpuContextCw;
	result.context_mxcsr = sFpuContextMxcsr;
	result.handled = sFpuHandled;

	pthread_join(sender, NULL);
	write(fd, &result, sizeof(result));
	_exit(0);
}


static void
fpu_signal_check(int mode, int delivery)
{
	static const char* kModes[] = { "keep", "live", "edit" };
	static const char* kDeliveries[] = { "restart", "eintr", "async" };
	char name[64];
	snprintf(name, sizeof(name), "fpu_signal.%s_%s", kModes[mode],
		kDeliveries[delivery]);

	int fds[2];
	if (pipe(fds) != 0) {
		report(name, false, "pipe: %s", strerror(errno));
		return;
	}
	fflush(stdout);
	pid_t child = fork();
	if (child == 0) {
		close(fds[0]);
		fpu_signal_child(fds[1], mode, delivery);
	}
	close(fds[1]);
	fpu_signal_result result = {};
	bool ran = child >= 0
		&& read(fds[0], &result, sizeof(result)) == sizeof(result);
	close(fds[0]);
	int status = -1;
	while (child >= 0 && waitpid(child, &status, 0) < 0 && errno == EINTR)
		;
	if (!ran || !result.handled) {
		report(name, false, "the probe did not finish (handler ran %d, "
			"wait status %#x)", result.handled, status);
		return;
	}

	unsigned int mask = mxcsr_mask();
	unsigned int programMxcsr = kFpuProgramMxcsr & mask;
	unsigned int wantCw = mode == FPU_SIGNAL_EDIT ? kFpuEditCw : kFpuProgramCw;
	unsigned int wantMxcsr = mode == FPU_SIGNAL_EDIT
		? kFpuEditMxcsr & mask : programMxcsr;
	bool contextRight = (result.context_cw & kFpuCwBits)
			== (kFpuProgramCw & kFpuCwBits)
		&& (result.context_mxcsr & ~kFpuMxcsrStatus) == programMxcsr;
	bool afterRight = (result.cw_after & kFpuCwBits) == (wantCw & kFpuCwBits)
		&& (result.mxcsr_after & ~kFpuMxcsrStatus) == wantMxcsr;
	bool readRight = delivery == FPU_DELIVERY_ASYNC
		|| (delivery == FPU_DELIVERY_RESTART ? result.read_result == 1
			: result.read_result < 0 && result.read_errno == EINTR);
	report(name, contextRight && afterRight && readRight,
		"after the return: FCW %#x MXCSR %#x (want %#x %#x); the handler's "
		"context: FCW %#x MXCSR %#x (want the program's %#x %#x); read %d "
		"(%s)", result.cw_after, result.mxcsr_after, wantCw, wantMxcsr,
		result.context_cw, result.context_mxcsr, kFpuProgramCw, programMxcsr,
		result.read_result, delivery == FPU_DELIVERY_ASYNC ? "no read"
			: result.read_result < 0 ? strerror(result.read_errno) : "data");
}


//! The other thread of fpu_syscall_child(): writes a byte after a while.
static void*
fpu_syscall_writer(void*)
{
	usleep(150000);
	char byte = 1;
	write(sFpuPipe[1], &byte, 1);
	return NULL;
}


/*!	No signal: the control words must survive a system call that returns
	at once and one that blocks while another thread runs (on CPUs with
	state beyond AVX the return reset them). Exit 0 when they did, else
	1 (after getuid()) or 2 (after the blocking read()).
*/
static void
fpu_syscall_child(int fd)
{
	if (pipe(sFpuPipe) != 0)
		_exit(7);
	pthread_t writer;
	if (pthread_create(&writer, NULL, fpu_syscall_writer, NULL) != 0)
		_exit(8);
	unsigned short cw = kFpuProgramCw;
	unsigned int mxcsr = kFpuProgramMxcsr & mxcsr_mask();
	asm volatile("fldcw %0" : : "m"(cw));
	asm volatile("ldmxcsr %0" : : "m"(mxcsr));

	fpu_signal_result result = {};
	getuid();
	unsigned short cwAfter = 0;
	unsigned int mxcsrAfter = 0;
	asm volatile("fnstcw %0" : "=m"(cwAfter));
	asm volatile("stmxcsr %0" : "=m"(mxcsrAfter));
	result.context_cw = cwAfter;
	result.context_mxcsr = mxcsrAfter;
		// (the values after the quick call)
	char byte;
	result.read_result = read(sFpuPipe[0], &byte, 1);
	asm volatile("fnstcw %0" : "=m"(cwAfter));
	asm volatile("stmxcsr %0" : "=m"(mxcsrAfter));
	result.cw_after = cwAfter;
	result.mxcsr_after = mxcsrAfter;
	result.handled = 1;
	pthread_join(writer, NULL);
	write(fd, &result, sizeof(result));
	_exit(0);
}


static void
fpu_syscall_check()
{
	const char* name = "fpu_signal.syscall_keep";
	int fds[2];
	if (pipe(fds) != 0) {
		report(name, false, "pipe: %s", strerror(errno));
		return;
	}
	fflush(stdout);
	pid_t child = fork();
	if (child == 0) {
		close(fds[0]);
		fpu_syscall_child(fds[1]);
	}
	close(fds[1]);
	fpu_signal_result result = {};
	bool ran = child >= 0
		&& read(fds[0], &result, sizeof(result)) == sizeof(result);
	close(fds[0]);
	int status = -1;
	while (child >= 0 && waitpid(child, &status, 0) < 0 && errno == EINTR)
		;
	if (!ran) {
		report(name, false, "the probe did not finish (wait status %#x)",
			status);
		return;
	}
	unsigned int programMxcsr = kFpuProgramMxcsr & mxcsr_mask();
	bool quickRight = (result.context_cw & kFpuCwBits)
			== (kFpuProgramCw & kFpuCwBits)
		&& (result.context_mxcsr & ~kFpuMxcsrStatus) == programMxcsr;
	bool blockRight = (result.cw_after & kFpuCwBits)
			== (kFpuProgramCw & kFpuCwBits)
		&& (result.mxcsr_after & ~kFpuMxcsrStatus) == programMxcsr;
	report(name, quickRight && blockRight && result.read_result == 1,
		"after getuid(): FCW %#x MXCSR %#x; after a blocking read() (%d): "
		"FCW %#x MXCSR %#x (want %#x %#x)", result.context_cw,
		result.context_mxcsr, result.read_result, result.cw_after,
		result.mxcsr_after, kFpuProgramCw, programMxcsr);
}


static const char* kFpuExecProbe = "--fpu-exec-probe";


//! The program run by exec in fpu_exec_check(): exit 0 for the initial state.
static int
fpu_exec_probe()
{
	unsigned short cw = 0;
	unsigned int mxcsr = 0;
	asm volatile("fnstcw %0" : "=m"(cw));
	asm volatile("stmxcsr %0" : "=m"(mxcsr));
	printf("CE-INFO renguin: exec probe: FCW %#x MXCSR %#x\n", cw, mxcsr);
	return (cw & kFpuCwBits) == (0x037F & kFpuCwBits)
			&& (mxcsr & ~kFpuMxcsrStatus) == 0x1F80
		? 0 : 1;
}


static void
fpu_exec_child()
{
	image_info info;
	int32 cookie = 0;
	while (get_next_image_info(0, &cookie, &info) == B_OK) {
		if (info.type != B_APP_IMAGE)
			continue;
		unsigned short cw = kFpuProgramCw;
		unsigned int mxcsr = kFpuProgramMxcsr & mxcsr_mask();
		asm volatile("fldcw %0" : : "m"(cw));
		asm volatile("ldmxcsr %0" : : "m"(mxcsr));
		char* arguments[] = { info.name, (char*)kFpuExecProbe, NULL };
		execv(info.name, arguments);
		_exit(9);
	}
	_exit(8);
}


static void
fpu_exec_check()
{
	int status = in_child(fpu_exec_child);
	report("fpu_signal.exec_initial",
		WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"wait status %#x (want exit 0: a program started by exec has the "
		"initial x87 control word and MXCSR, not its caller's; 1 means it "
		"had the caller's)", status);
}


// fix/native-signal-fpu, architect's decision of 2026-11-29: a new thread
// (spawn_thread(), pthread_create()) and a fork child start with their
// creator's x87 control word and MXCSR (POSIX, Linux); exec starts from the
// initial ones (fpu_signal.exec_initial).

static const unsigned short kFpuNoiseCw = 0x047F;
	// round down, 24-bit precision: a third value, another thread's
static const unsigned int kFpuNoiseMxcsr = 0x3F80;
	// round down

static volatile int sFpuNoiseStop;
static volatile unsigned int sFpuEntryCw;
static volatile unsigned int sFpuEntryMxcsr;
static volatile int sFpuEntryRound;


static bool
fpu_words_are(unsigned int cw, unsigned int mxcsr, unsigned int wantCw,
	unsigned int wantMxcsr)
{
	return (cw & kFpuCwBits) == (wantCw & kFpuCwBits)
		&& (mxcsr & ~kFpuMxcsrStatus) == (wantMxcsr & mxcsr_mask());
}


static void
fpu_read_words(unsigned int* cw, unsigned int* mxcsr)
{
	unsigned short control = 0;
	unsigned int sse = 0;
	asm volatile("fnstcw %0" : "=m"(control));
	asm volatile("stmxcsr %0" : "=m"(sse));
	*cw = control;
	*mxcsr = sse;
}


static void
fpu_load_words(unsigned short cw, unsigned int mxcsr)
{
	mxcsr &= mxcsr_mask();
	asm volatile("fldcw %0" : : "m"(cw));
	asm volatile("ldmxcsr %0" : : "m"(mxcsr));
}


//! Another thread of the team with a third value, so that a leak shows.
static status_t
fpu_noise_thread(void*)
{
	fpu_load_words(kFpuNoiseCw, kFpuNoiseMxcsr);
	while (!sFpuNoiseStop)
		asm volatile("pause");
	return 0;
}


static void
fpu_entry_handler(int, siginfo_t*, void* _context)
{
	ucontext_t* context = (ucontext_t*)_context;
	sFpuContextCw = context->uc_mcontext.fpu.fp_fxsave.control;
	sFpuContextMxcsr = context->uc_mcontext.fpu.fp_fxsave.mxcsr;
	sFpuHandled = 1;
}


static status_t
fpu_entry_thread(void*)
{
	unsigned int cw, mxcsr;
	fpu_read_words(&cw, &mxcsr);
	sFpuEntryCw = cw;
	sFpuEntryMxcsr = mxcsr;
	sFpuEntryRound = fegetround();
	return 0;
}


/*!	fpu_signal.first_entry_signal: a thread created suspended and signalled
	before it runs: the handler runs at its first entry to userland. Its
	context and the thread's state after it must show the creator's words,
	not another thread's (a noise thread with a third value spins on the
	team's CPUs meanwhile) and not the initial ones.
*/
static void
fpu_first_entry_child(int fd)
{
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = fpu_entry_handler;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGUSR2, &action, NULL);

	system_info info;
	get_system_info(&info);
	int noiseCount = info.cpu_count > 0 ? (int)info.cpu_count : 1;
	if (noiseCount > 8)
		noiseCount = 8;
	thread_id noise[8];
	for (int i = 0; i < noiseCount; i++) {
		noise[i] = spawn_thread(fpu_noise_thread, "fpu noise",
			B_NORMAL_PRIORITY, NULL);
		resume_thread(noise[i]);
	}
	snooze(50000);

	fpu_load_words(kFpuProgramCw, kFpuProgramMxcsr);
	thread_id thread = spawn_thread(fpu_entry_thread, "fpu first entry",
		B_NORMAL_PRIORITY, NULL);
	fpu_signal_result result = {};
	if (thread >= 0 && send_signal(thread, SIGUSR2) == B_OK
		&& resume_thread(thread) == B_OK) {
		status_t ignored;
		wait_for_thread(thread, &ignored);
	}
	sFpuNoiseStop = 1;
	for (int i = 0; i < noiseCount; i++) {
		status_t ignored;
		wait_for_thread(noise[i], &ignored);
	}
	result.handled = sFpuHandled;
	result.context_cw = sFpuContextCw;
	result.context_mxcsr = sFpuContextMxcsr;
	result.cw_after = sFpuEntryCw;
	result.mxcsr_after = sFpuEntryMxcsr;
	write(fd, &result, sizeof(result));
	_exit(0);
}


static void*
fpu_entry_pthread(void*)
{
	fpu_entry_thread(NULL);
	return NULL;
}


//! fpu_signal.thread_inherit: pthread_create() after fesetround() and MXCSR.
static void
fpu_thread_inherit_child(int fd)
{
	fpu_load_words(kFpuProgramCw, kFpuProgramMxcsr);
	fesetround(FE_TOWARDZERO);
		// (already the rounding of both words; as a program would do it)
	pthread_t thread;
	fpu_signal_result result = {};
	if (pthread_create(&thread, NULL, fpu_entry_pthread, NULL) == 0) {
		pthread_join(thread, NULL);
		result.handled = 1;
	}
	result.cw_after = sFpuEntryCw;
	result.mxcsr_after = sFpuEntryMxcsr;
	result.read_result = sFpuEntryRound;
	write(fd, &result, sizeof(result));
	_exit(0);
}


//! fpu_signal.fork_inherit: the fork child's words.
static void
fpu_fork_inherit_child(int fd)
{
	fpu_load_words(kFpuProgramCw, kFpuProgramMxcsr);
	pid_t child = fork();
	if (child == 0) {
		fpu_signal_result result = {};
		unsigned int cw, mxcsr;
		fpu_read_words(&cw, &mxcsr);
		result.cw_after = cw;
		result.mxcsr_after = mxcsr;
		result.read_result = fegetround();
		result.handled = 1;
		write(fd, &result, sizeof(result));
		_exit(0);
	}
	int status;
	while (child > 0 && waitpid(child, &status, 0) < 0 && errno == EINTR)
		;
	_exit(0);
}


//! Runs \a function in a forked child and reads its result.
static bool
fpu_run_child(void (*function)(int), fpu_signal_result& result, int& status)
{
	int fds[2];
	if (pipe(fds) != 0)
		return false;
	fflush(stdout);
	pid_t child = fork();
	if (child == 0) {
		close(fds[0]);
		function(fds[1]);
	}
	close(fds[1]);
	bool ran = child >= 0
		&& read(fds[0], &result, sizeof(result)) == sizeof(result);
	close(fds[0]);
	status = -1;
	while (child >= 0 && waitpid(child, &status, 0) < 0 && errno == EINTR)
		;
	return ran && result.handled;
}


static void
fpu_inherit_checks()
{
	fpu_signal_result result = {};
	int status;
	bool ran = fpu_run_child(fpu_first_entry_child, result, status);
	report("fpu_signal.first_entry_signal", ran
		&& fpu_words_are(result.context_cw, result.context_mxcsr,
			kFpuProgramCw, kFpuProgramMxcsr)
		&& fpu_words_are(result.cw_after, result.mxcsr_after, kFpuProgramCw,
			kFpuProgramMxcsr),
		"handler ran %d (wait status %#x); its context: FCW %#x MXCSR %#x; "
		"the thread after it: FCW %#x MXCSR %#x (want the creator's %#x %#x; "
		"another thread's are %#x %#x, the initial ones 0x37f 0x1f80)",
		result.handled, status, result.context_cw, result.context_mxcsr,
		result.cw_after, result.mxcsr_after, kFpuProgramCw,
		kFpuProgramMxcsr & mxcsr_mask(), kFpuNoiseCw, kFpuNoiseMxcsr);

	result = fpu_signal_result();
	ran = fpu_run_child(fpu_thread_inherit_child, result, status);
	report("fpu_signal.thread_inherit", ran
		&& fpu_words_are(result.cw_after, result.mxcsr_after, kFpuProgramCw,
			kFpuProgramMxcsr)
		&& result.read_result == FE_TOWARDZERO,
		"the new thread: FCW %#x MXCSR %#x, fegetround() %#x (want the "
		"creator's %#x %#x, FE_TOWARDZERO %#x; wait status %#x)",
		result.cw_after, result.mxcsr_after, result.read_result,
		kFpuProgramCw, kFpuProgramMxcsr & mxcsr_mask(), FE_TOWARDZERO,
		status);

	result = fpu_signal_result();
	ran = fpu_run_child(fpu_fork_inherit_child, result, status);
	report("fpu_signal.fork_inherit", ran
		&& fpu_words_are(result.cw_after, result.mxcsr_after, kFpuProgramCw,
			kFpuProgramMxcsr)
		&& result.read_result == FE_TOWARDZERO,
		"the fork child: FCW %#x MXCSR %#x, fegetround() %#x (want the "
		"parent's %#x %#x, FE_TOWARDZERO %#x; wait status %#x)",
		result.cw_after, result.mxcsr_after, result.read_result,
		kFpuProgramCw, kFpuProgramMxcsr & mxcsr_mask(), FE_TOWARDZERO,
		status);
}


/*!	batch 18 (R13b PR 4): the context switch loads the GDT TLS entries, the
	LDT and %fs/%gs of i386 Linux threads only; native threads see no
	change. Two native threads read their %fs and %gs selectors, the word
	at %fs:0 (the TLS block) and a thread_local value while
	"i386-tls spin" keeps switching %gs between two thread areas in two
	processes, all yielding, on the same CPUs.
*/
static volatile bool sNativeSegmentsStop;

struct native_segments_result {
	unsigned short	fs, gs;
	long			rounds;
	long			failures;
};

static thread_local long sNativeSegmentsValue;

static void*
native_segments_thread(void* _result)
{
	native_segments_result* result = (native_segments_result*)_result;
	sNativeSegmentsValue = (long)(addr_t)result;
	void* base;
	asm volatile("movq %%fs:0, %0" : "=r"(base));
	asm volatile("movw %%fs, %0; movw %%gs, %1"
		: "=r"(result->fs), "=r"(result->gs));
	while (!sNativeSegmentsStop) {
		unsigned short fs, gs;
		void* now;
		asm volatile("movw %%fs, %0; movw %%gs, %1; movq %%fs:0, %2"
			: "=r"(fs), "=r"(gs), "=r"(now));
		if (fs != result->fs || gs != result->gs || now != base
			|| sNativeSegmentsValue != (long)(addr_t)result)
			result->failures++;
		result->rounds++;
		sched_yield();
	}
	return NULL;
}


static void
native_segments_check()
{
	std::string command = std::string("cd ") + kWork
		+ " && timeout 60 ./i386-tls spin 3 2>&1";
	fflush(stdout);
	FILE* program = popen(command.c_str(), "r");
	if (program == NULL) {
		report("ia32.native_segments", false, "popen: %s", strerror(errno));
		return;
	}
	char line[256] = "";
	std::string output;
	if (fgets(line, sizeof(line), program) != NULL)
		output += line;

	native_segments_result results[2] = {};
	pthread_t threads[2];
	sNativeSegmentsStop = false;
	int started = 0;
	for (int i = 0; i < 2; i++) {
		if (pthread_create(&threads[i], NULL, native_segments_thread,
				&results[i]) == 0)
			started++;
	}
	snooze(2500000);
	sNativeSegmentsStop = true;
	for (int i = 0; i < started; i++)
		pthread_join(threads[i], NULL);

	while (fgets(line, sizeof(line), program) != NULL)
		output += line;
	int status = pclose(program);
	while (!output.empty() && output.back() == '\n')
		output.pop_back();

	long rounds = 0, failures = 0;
	for (int i = 0; i < started; i++) {
		rounds += results[i].rounds;
		failures += results[i].failures;
	}
	report("ia32.native_segments", started == 2 && rounds > 0
			&& failures == 0 && results[0].fs == 0 && results[0].gs == 0
			&& output == "spin\nspin ok" && status == 0,
		"native: %ld rounds, %ld changed (%%fs %#x, %%gs %#x at the start); "
		"i386-tls spin: [%s], status %#x", rounds, failures, results[0].fs,
		results[0].gs, one_line(output).c_str(), status);
}


static void
run_ia32_native_checks()
{
	int status = in_child(int80_child);
	report("ia32.native_int80", WIFEXITED(status) && WEXITSTATUS(status) == 60,
		"wait status %#x (want exit 60: the fault handler was told the "
		"int 0x80; 77 is Haiku's exit_team having run)", status);

	status = in_child(syscall32_child);
	int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	report("ia32.native_syscall32", code == 61 || code == 71,
		"%s; wait status %#x (want exit 61 or 71: fault at the SYSCALL, a "
		"64-bit handler, the 32-bit code resumed and returned)",
		code == 61 ? "SIGBUS: CSTAR stub reached"
			: code == 71 ? "SIGILL: #UD, the CPU does not use CSTAR; stub "
				"not exercised" : "no fault path", status);

	status = in_child(sigreturn_cs_child);
	report("ia32.native_sigreturn_cs",
		WIFEXITED(status) && WEXITSTATUS(status) == 62,
		"wait status %#x (want exit 62: back in the 64-bit user code "
		"segment)", status);

	status = in_child(forge_rip_child);
	report("ia32.native_sigreturn_rip",
		WIFEXITED(status) && WEXITSTATUS(status) == 63,
		"wait status %#x (want exit 63: a non-canonical instruction pointer "
		"in the context ends in SIGSEGV in userland)", status);

	status = in_child(forge_mxcsr_child);
	report("ia32.native_sigreturn_mxcsr",
		WIFEXITED(status) && WEXITSTATUS(status) == 64,
		"wait status %#x (want exit 64: MXCSR's reserved bits cleared, the "
		"thread runs on)", status);

	status = in_child(forge_xstate_child);
	report("ia32.native_sigreturn_xstate",
		WIFEXITED(status) && WEXITSTATUS(status) == 64,
		"wait status %#x (want exit 64: the XSAVE header made valid, the "
		"thread runs on)", status);

	debugger_state_check();
	native_segments_check();

	x87_signal_check();
	x87_debugger_check();

	for (int mode = FPU_SIGNAL_KEEP; mode <= FPU_SIGNAL_EDIT; mode++) {
		for (int delivery = FPU_DELIVERY_RESTART;
				delivery <= FPU_DELIVERY_ASYNC; delivery++)
			fpu_signal_check(mode, delivery);
	}
	fpu_syscall_check();
	fpu_exec_check();
	fpu_inherit_checks();
}


/*!	batch 17 (R3b review): truncate() and ftruncate() to a negative size on a
	ramfs mounted with size= (as Renguin's tmpfs) fail with EINVAL and leave
	the file and the free space as they were; the limit still holds after.
*/
static void
ramfs_negative_size()
{
	const char* kDir = "/tmp/renga-ramfs-negsize";
	const char* kFile = "/tmp/renga-ramfs-negsize/f";
	mkdir(kDir, 0755);
	dev_t device = fs_mount_volume(kDir, NULL, "ramfs", 0, "size=1048576");
	if (device < 0) {
		report("ramfs.negative_size", false, "mount: %s", strerror(device));
		rmdir(kDir);
		return;
	}
	static char chunk[65536];
	memset(chunk, 'x', sizeof(chunk));
	int fd = open(kFile, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	for (int i = 0; fd >= 0 && i < 8; i++) {
		if (write(fd, chunk, sizeof(chunk)) != (ssize_t)sizeof(chunk))
			break;
	}
	fs_info before, after;
	bool infoBefore = fs_stat_dev(device, &before) == 0;
	int byPath = truncate(kFile, -1) == 0 ? 0 : errno;
	int byFD = ftruncate(fd, -4096) == 0 ? 0 : errno;
	struct stat st;
	off_t size = fstat(fd, &st) == 0 ? st.st_size : -2;
	bool infoAfter = fs_stat_dev(device, &after) == 0;
	// the limit still holds: 1 MiB more does not fit next to 512 KiB
	long written = 0;
	int full = 0;
	lseek(fd, 0, SEEK_END);
	for (int i = 0; fd >= 0 && i < 16; i++) {
		ssize_t bytes = write(fd, chunk, sizeof(chunk));
		if (bytes < 0) {
			full = errno;
			break;
		}
		written += bytes;
	}
	if (fd >= 0)
		close(fd);
	unlink(kFile);
	fs_unmount_volume(kDir, 0);
	rmdir(kDir);
	bool sameFree = infoBefore && infoAfter
		&& before.free_blocks == after.free_blocks;
	report("ramfs.negative_size", byPath == EINVAL && byFD == EINVAL
			&& size == 524288 && sameFree && full == ENOSPC
			&& written <= 524288,
		"truncate(-1) %s, ftruncate(-4096) %s, size %lld, free blocks "
		"%lld then %lld, then %ld more bytes written (%s)",
		strerror(byPath), strerror(byFD), (long long)size,
		infoBefore ? (long long)before.free_blocks : -1LL,
		infoAfter ? (long long)after.free_blocks : -1LL, written,
		strerror(full));
}


/*!	batch 17 (R1c): libc-seccomp-tsync's logname part ran a program named
	"rg-<ESC>[7m-\\-<0x01>" under a LOG filter for getppid; the kernel's
	seccomp line names it with those bytes escaped (seccomp.cpp,
	log_action()), never raw. Checked straight after that program
	(batch 20): checked at the end of the program list, the line had
	already left both syslog files in renga-raw sweeps (runs
	20261215-155034, -173646 and -191923; whole on the serial port each
	time). syslog_daemon may write the line a little later: up to 20 s.
	Read here, minimum images have no grep. On failure the sizes of both
	files are reported, to tell a rotation from a lost line.
*/
static void
check_seccomp_log_name()
{
	const char* kSyslog = "/boot/system/var/log/syslog";
	const char* kSyslogOld = "/boot/system/var/log/syslog.old";
	const char* kEscaped = "(rg-\\x1b[7m-\\x5c-\\x01): system call 110 ";
	const char* kRaw = "(rg-\x1b[7m-\\-\x01): system call 110 ";
	bool escaped = false;
	for (int attempt = 0; attempt < 20 && !escaped; attempt++) {
		if (attempt > 0)
			sleep(1);
		escaped = file_has(kSyslog, kEscaped)
			|| file_has(kSyslogOld, kEscaped);
	}
	bool raw = file_has(kSyslog, kRaw) || file_has(kSyslogOld, kRaw);
	struct stat current;
	struct stat old;
	if (stat(kSyslog, &current) != 0)
		current.st_size = -1;
	if (stat(kSyslogOld, &old) != 0)
		old.st_size = -1;
	report("seccomp_log_name", escaped && !raw,
		"the name escaped in syslog or syslog.old: %s; raw: %s (sizes %"
			B_PRIdOFF " and %" B_PRIdOFF ")",
		escaped ? "yes" : "no", raw ? "yes" : "no", current.st_size,
		old.st_size);
}


/*!	batch 20 (R20): Renguin's performance numbers (linux/bench.c: getpid,
	futex and epoll round trips, fork and exec of a dynamic program), each
	as a multiple of one native system call (is_computer_on()) timed in the
	same run, so that a slower or busier host moves both and the ratio
	stays. A check fails when its ratio is above baseline * tolerance; a
	baseline of 0 only records the number. Baselines: the highest ratio of
	four runs in QEMU with KVM (nested, under WSL2 on the development
	host), minimum-raw, one CPU (runs 20261214-055748, -060036, -060519,
	-060808). getpid and spawn were steady (1.4 each time; spawn within 12 %) and fail on a 20 %
	regression (docs/design/renguin-completion.md, R20). futex and epoll
	wake another thread, which under nested KVM depends on the host's
	scheduling: their ratios spread 2.9x and 1.9x over the four runs
	(futex 34.8-99.8, epoll 101-196), so they fail only above twice the
	worst run; their 20 % gate needs a quieter host or hardware.
*/
struct BenchBaseline {
	const char*	name;			// renguin.bench.<name>, bench.c's line
	const char*	unit;
	double		toNs;			// the line's unit in nanoseconds
	double		baseline;		// the ratio to a native call, or 0
	double		tolerance;		// fails above baseline * tolerance
};

static const BenchBaseline kBenchBaselines[] = {
	{ "getpid_ns",	"ns",	1,		1.4,	1.2 },
	{ "futex_ns",	"ns",	1,		99.8,	2.0 },
	{ "epoll_ns",	"ns",	1,		196.0,	2.0 },
	{ "spawn_us",	"us",	1000,	6984.1,	1.2 },
	{ NULL, NULL, 0, 0, 0 }
};


//! Nanoseconds of one native system call: the median of seven batches.
static double
native_syscall_ns()
{
	const int kCalls = 20000;
	double samples[7];
	for (int batch = 0; batch < 7; batch++) {
		bigtime_t start = system_time();
		for (int i = 0; i < kCalls; i++)
			is_computer_on();
		samples[batch] = (system_time() - start) * 1000.0 / kCalls;
	}
	std::sort(samples, samples + 7);
	return samples[3];
}


static void
run_bench()
{
	double nativeNs = native_syscall_ns();
	std::string output = run(std::string("cd ") + kWork
		+ " && timeout 300 ./bench 2>&1");
	printf("CE-INFO renguin: bench: native system call %.0f ns; %s\n",
		nativeNs, one_line(output).c_str());
	fflush(stdout);
	// Renga: the baselines were measured with one CPU. With more, futex and
	// epoll wake a thread on another CPU (an inter-processor interrupt,
	// costly in QEMU): 524 native system calls at --smp 2 against 121
	// (sweep merge-group2b, 2026-12-19). The numbers are still reported.
	system_info systemInfo;
	get_system_info(&systemInfo);
	const uint32 cpuCount = systemInfo.cpu_count;
	for (int i = 0; kBenchBaselines[i].name != NULL; i++) {
		const BenchBaseline& bench = kBenchBaselines[i];
		std::string key = std::string(bench.name) + " ";
		size_t at = output.find(key);
		unsigned long long value = 0;
		bool found = at != std::string::npos
			&& sscanf(output.c_str() + at + key.size(), "%llu", &value) == 1
			&& value > 0;
		std::string name = std::string("bench.")
			+ std::string(bench.name).substr(0,
				std::string(bench.name).rfind('_'));
		if (!found || nativeNs <= 0) {
			report(name.c_str(), false, "no %s from bench: %s", bench.name,
				one_line(output).c_str());
			continue;
		}
		double ratio = value * bench.toNs / nativeNs;
		if (bench.baseline <= 0) {
			report(name.c_str(), true, "%llu %s, %.1f native system calls "
				"(%.0f ns); no baseline yet", value, bench.unit, ratio,
				nativeNs);
			continue;
		}
		if (cpuCount > 1) {
			report(name.c_str(), true, "%llu %s, %.1f native system calls "
				"(%.0f ns); the baseline (%.1f) is for one CPU, this run "
				"has %" B_PRIu32, value, bench.unit, ratio, nativeNs,
				bench.baseline, cpuCount);
			continue;
		}
		double limit = bench.baseline * bench.tolerance;
		report(name.c_str(), ratio <= limit, "%llu %s, %.1f native system "
			"calls (%.0f ns); baseline %.1f, limit %.1f", value, bench.unit,
			ratio, nativeNs, bench.baseline, limit);
	}
}



int
main(int argc, char** argv)
{
	if (argc > 1 && strcmp(argv[1], kFpuExecProbe) == 0)
		return fpu_exec_probe();

	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	if (access(kSource, F_OK) != 0) {
		printf("CE-INFO renguin: no Linux test programs on this image\n");
		printf("CE-SUITE %s DONE failures=0\n", SUITE);
		return 0;
	}

	report("module", access(kModule, F_OK) == 0, "%s: %s", kModule,
		access(kModule, F_OK) == 0 ? "installed" : strerror(errno));

	// batch 14: the Linux roots take room; the suites that write need it
	// (harness minimum images are 512 MiB, RengaBuildProfiles)
	fs_info info;
	dev_t boot = dev_for_path("/boot");
	bool known = boot >= 0 && fs_stat_dev(boot, &info) == 0;
	off_t freeBytes = known ? info.free_blocks * info.block_size : 0;
	off_t totalBytes = known ? info.total_blocks * info.block_size : 0;
	report("boot_free", known && freeBytes >= 128LL * 1024 * 1024,
		"/boot: %lld MiB free of %lld MiB (want at least 128 MiB)",
		(long long)(freeBytes / (1024 * 1024)),
		(long long)(totalBytes / (1024 * 1024)));

	std::string setup = std::string("rm -rf ") + kWork + " && cp -r "
		+ kSource + " " + kWork + " && chmod +x " + kWork + "/* && echo ok";
	if (run(setup).find("ok") == std::string::npos) {
		report("setup", false, "could not copy the programs to %s", kWork);
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}

	std::string expectedPath = std::string(kWork) + "/expected.txt";
	FILE* expected = fopen(expectedPath.c_str(), "r");
	if (expected == NULL) {
		report("setup", false, "no %s", expectedPath.c_str());
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}

	char line[2048];
	bool seccompLogChecked = false;
	while (fgets(line, sizeof(line), expected) != NULL) {
		std::string text(line);
		while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
			text.pop_back();
		if (text.empty() || text[0] == '#')
			continue;
		std::vector<std::string> fields;
		size_t start = 0;
		for (int i = 0; i < 3; i++) {
			size_t bar = text.find('|', start);
			if (bar == std::string::npos)
				break;
			fields.push_back(text.substr(start, bar - start));
			start = bar + 1;
		}
		if (fields.size() != 3)
			continue;
		fields.push_back(text.substr(start));
		const std::string& program = fields[0];
		int wantStatus = atoi(fields[2].c_str());
		std::string want = unescape(fields[3]);

		// a hung program fails after a minute instead of stopping the run
		std::string command = std::string("cd ") + kWork
			+ " && { timeout 60 ./" + program + " " + fields[1]
			+ " 2>/dev/null; printf '\\nCE-RC:%d\\n' $?; }";
		bigtime_t started = system_time();
		std::string output = run(command);
		bigtime_t took = system_time() - started;
		size_t marker = output.rfind("\nCE-RC:");
		int status = -1;
		std::string got;
		if (marker != std::string::npos) {
			status = atoi(output.c_str() + marker + 7);
			got = output.substr(0, marker);
			// the shell's $(...) drops trailing line breaks; so does
			// expected.txt
			while (!got.empty() && got.back() == '\n')
				got.pop_back();
		}
		bool pass = status == wantStatus && got == want;
		if (is_pending(program)) {
			printf("CE-INFO renguin: %s (pending) %s: exit %d, output [%s]\n",
				program.c_str(), pass ? "passes now" : "fails",
				status, one_line(got).c_str());
			fflush(stdout);
			continue;
		}
		report(program.c_str(), pass,
			"exit %d (want %d), %.0f ms, output [%s]%s%s%s", status,
			wantStatus, took / 1000.0, one_line(got).c_str(),
			pass ? "" : " (want [", pass ? "" : one_line(want).c_str(),
			pass ? "" : "])");
		if (program == "libc-seccomp-tsync") {
			check_seccomp_log_name();
			seccompLogChecked = true;
		}
	}
	fclose(expected);
	if (!seccompLogChecked) {
		report("seccomp_log_name", false,
			"libc-seccomp-tsync did not run, so its line was not checked");
	}

	// GPU item step 2c: the Renguin Manager's sandbox_dri switch, off, keeps
	// the render node from a confined sandbox (the kernel reads the
	// setting at every exec); the settings file is put back as it was
	{
		std::string command = std::string(
			"f=~/config/settings/kernel/drivers/renguin; "
			"mkdir -p ~/config/settings/kernel/drivers; "
			"if [ -e $f ]; then cp $f /tmp/renguin-settings.save; fi; "
			// an earlier sandbox_dri line would win: the file without it
			"{ if [ -e /tmp/renguin-settings.save ]; then "
			"while IFS= read -r l; do case \"$l\" in sandbox_dri*) ;; "
			"*) printf '%s\\n' \"$l\";; esac; "
			"done < /tmp/renguin-settings.save; fi; "
			"echo 'sandbox_dri false'; } > $f.new && mv $f.new $f; cd ") + kWork
			+ " && { timeout 60 ./libc-drm --only confined-off 2>&1;"
			" printf '\\nCE-RC:%d\\n' $?; }; "
			"if [ -e /tmp/renguin-settings.save ]; then "
			"mv /tmp/renguin-settings.save $f; else rm -f $f; fi";
		std::string output = run(command);
		size_t marker = output.rfind("\nCE-RC:");
		int status = marker != std::string::npos
			? atoi(output.c_str() + marker + 7) : -1;
		bool pass = status == 0
			&& output.find("confined-off\nok") != std::string::npos;
		report("sandbox_dri_switch", pass, "exit %d, output [%s]", status,
			one_line(output).c_str());
	}

	// batch 10: what libc-xattr left, seen natively (user.NAME is the BFS
	// attribute NAME; BEOS:TYPE got its MIME string type)
	std::string attributes = run("/bin/listattr /tmp/renguin-xattr-native "
		"2>&1; /bin/catattr -r BEOS:TYPE /tmp/renguin-xattr-native 2>&1");
	report("xattr.native", attributes.find("MIME String") != std::string::npos
			&& attributes.find("renguin.note") != std::string::npos
			&& attributes.find("text/x-renguin") != std::string::npos,
		"%s", one_line(attributes).c_str());
	run("rm -f /tmp/renguin-xattr-native");

	// batch 17 (R3b review): a negative size written to a ramfs file with a
	// size limit (Renguin's tmpfs volumes) is refused and changes nothing;
	// before, DataContainer::Resize() gave back charges never taken, so the
	// limit stopped holding
	ramfs_negative_size();

	// batch 20 (R20): performance, against baselines
	run_bench();

	// batch 17 (R1c, security model section 8): libseccomp's own live
	// tests (root/build-libseccomp-tests.sh), run by libseccomp-live as its
	// tests/regression does. The pass count is recorded and never goes
	// down: 9 of its 11 lines since R1c (API level 4; the two USER_NOTIF
	// tests need level 5 and are skipped, as on a Linux kernel without
	// SECCOMP_FILTER_FLAG_NEW_LISTENER).
	const int kLibseccompLivePassed = 9;
	std::string live = run(std::string("cd ") + kWork + "/libseccomp && "
		"timeout 300 ../libseccomp-live . 2>&1");
	int livePassed = -1, liveFailed = -1, liveSkipped = -1, liveApi = -1;
	size_t summary = live.rfind("libseccomp live: api ");
	if (summary != std::string::npos) {
		sscanf(live.c_str() + summary, "libseccomp live: api %d, %d passed, "
			"%d failed, %d skipped", &liveApi, &livePassed, &liveFailed,
			&liveSkipped);
	}
	report("libseccomp_live", liveFailed == 0
			&& livePassed >= kLibseccompLivePassed,
		"api %d, %d passed (at least %d), %d failed, %d skipped: %s",
		liveApi, livePassed, kLibseccompLivePassed, liveFailed, liveSkipped,
		one_line(live).c_str());

	// batch 17 (R13a): which path libc-ia32's SYSCALL probes took
	std::string path = run("cat /tmp/renguin-ia32-path 2>&1");
	while (!path.empty() && path.back() == '\n')
		path.pop_back();
	// batch 18 (R13b PR 1): the CSTAR stub's #GP reaches a Linux program
	// as SIGSEGV, as on Linux (SIGBUS before)
	report("ia32.syscall32_path", path.compare(0, 8, "SIGSEGV:") == 0
			|| path.compare(0, 7, "SIGILL:") == 0,
		"%s", path.c_str());
	run("rm -f /tmp/renguin-ia32-path");

	run_brand_checks();
	run_ia32_native_checks();
	run_root_checks();
	run_debian_checks();
	run_debian_i386_checks();
	run_chromium_check();
	run_wine_checks();
	run_ladder_checks();
	run_flatpak_checks();

	std::string native = run("/bin/uname -s 2>&1");
	report("native_after", !native.empty()
			&& native.find("Linux") == std::string::npos,
		"uname -s after the Linux programs: %s", one_line(native).c_str());

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	fflush(stdout);
	return sFailures != 0;
}

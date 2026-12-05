/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * renguin_test chrome.sandbox_* (batch 17, R6): Chromium's sandbox, seen
 * from the outside, as Linux shows it.
 *
 *   chrome-sandbox-probe <chromium binary> <user data dir> <syscall nr>
 *       <page URL> [<extra Chromium flags>...]
 *
 * 1. Starts Chromium headless with --remote-debugging-pipe (the DevTools
 *    protocol on descriptors 3 and 4: no network, no client library) and
 *    reads chrome://sandbox, the page that says which layers the zygote
 *    and its children run under (headless --dump-dom cannot load a chrome://
 *    page, the protocol can). Prints "SANDBOX <line>" per line of it.
 * 2. Opens <page URL>, finds its renderer with SystemInfo.getProcessInfo and
 *    makes the renderer's main thread call system call <syscall nr>, which
 *    the renderer's seccomp-bpf policy forbids: the probe seizes the thread
 *    (ptrace), waits for its next syscall-enter-stop (a script run through
 *    the protocol wakes it) and changes the call's number there, which is
 *    what the filters then see (Linux's syscall-enter-stop comes before
 *    seccomp; so does Renguin's, security model section 5.2). The SIGSYS
 *    that follows arrives as a signal-delivery-stop: its siginfo is printed
 *    ("SIGSYS code ... syscall ... arch ..."), then the signal is delivered,
 *    and Chromium's own SIGSYS handler ("seccomp-bpf failure in syscall")
 *    ends the renderer. A renderer that is still starting has no policy
 *    yet, and its changed call runs (seen once, run 20261204-165953: a new
 *    renderer's mprotect()): the probe then tries the other renderers and,
 *    2 s later, that one again, which must trap by then
 *    ("RESULT unfiltered_left 0").
 * Prints "RESULT <key> <value>" lines for renguin_test; exits 0 when it got
 * as far as the end, whatever it found.
 *
 * Built with the build host's Linux gcc, static (glibc), like the other
 * programs in this directory; also runs on a Linux host as is, which is how
 * its expectations were taken (docs/design/renguin-security-model.md,
 * section 9).
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <stdbool.h>
#include <sys/ptrace.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/wait.h>

#ifndef PTRACE_GET_SYSCALL_INFO
#	define PTRACE_GET_SYSCALL_INFO 0x420e
#endif
#ifndef SYS_SECCOMP
#	define SYS_SECCOMP 1
#endif


static int sToChrome = -1;
static int sFromChrome = -1;
static int sNextId = 0;
static char* sBuffer = NULL;	// unread bytes from Chromium
static size_t sBuffered = 0;


static double
now()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}


//! Sends one DevTools message; returns its id.
static int
send_message(const char* session, const char* method, const char* format,
	...)
{
	char params[4096];
	va_list args;
	va_start(args, format);
	vsnprintf(params, sizeof(params), format, args);
	va_end(args);
	char message[8192];
	int id = ++sNextId;
	int length;
	if (session != NULL) {
		length = snprintf(message, sizeof(message),
			"{\"id\":%d,\"sessionId\":\"%s\",\"method\":\"%s\",\"params\":%s}",
			id, session, method, params);
	} else {
		length = snprintf(message, sizeof(message),
			"{\"id\":%d,\"method\":\"%s\",\"params\":%s}", id, method, params);
	}
	message[length++] = '\0';
	if (write(sToChrome, message, length) != length)
		return -1;
	return id;
}


/*!	Waits up to \a seconds for the reply to message \a id; returns it
	(malloc()ed) or NULL. Other messages (events) are dropped.
*/
static char*
wait_reply(int id, double seconds)
{
	char want[32];
	snprintf(want, sizeof(want), "{\"id\":%d,", id);
	double deadline = now() + seconds;
	for (;;) {
		// whole messages first
		char* end;
		while ((end = memchr(sBuffer, '\0', sBuffered)) != NULL) {
			size_t length = end - sBuffer + 1;
			char* message = NULL;
			if (strncmp(sBuffer, want, strlen(want)) == 0)
				message = strdup(sBuffer);
			memmove(sBuffer, sBuffer + length, sBuffered - length);
			sBuffered -= length;
			if (message != NULL)
				return message;
		}
		double left = deadline - now();
		if (left <= 0)
			return NULL;
		struct pollfd fd = { sFromChrome, POLLIN, 0 };
		if (poll(&fd, 1, (int)(left * 1000) + 1) <= 0)
			continue;
		char chunk[65536];
		ssize_t got = read(sFromChrome, chunk, sizeof(chunk));
		if (got <= 0)
			return NULL;
		sBuffer = realloc(sBuffer, sBuffered + got);
		memcpy(sBuffer + sBuffered, chunk, got);
		sBuffered += got;
	}
}


//! A string field \a name of \a json (the first one), unescaped; or NULL.
static char*
string_field(const char* json, const char* name)
{
	if (json == NULL)
		return NULL;
	char key[64];
	snprintf(key, sizeof(key), "\"%s\":\"", name);
	const char* start = strstr(json, key);
	if (start == NULL)
		return NULL;
	start += strlen(key);
	char* value = malloc(strlen(start) + 1);
	char* out = value;
	for (const char* in = start; *in != '\0' && *in != '"'; in++) {
		if (*in == '\\' && in[1] != '\0') {
			in++;
			switch (*in) {
				case 'n': *out++ = '\n'; break;
				case 't': *out++ = '\t'; break;
				case 'u': in += 4; *out++ = '?'; break;
				default: *out++ = *in; break;
			}
		} else
			*out++ = *in;
	}
	*out = '\0';
	return value;
}


static char*
call(const char* session, const char* method, double seconds,
	const char* format, ...)
{
	char params[4096];
	va_list args;
	va_start(args, format);
	vsnprintf(params, sizeof(params), format, args);
	va_end(args);
	int id = send_message(session, method, "%s", params);
	return id < 0 ? NULL : wait_reply(id, seconds);
}


//! Opens \a url in a new target; returns the flattened session's id.
static char*
open_page(const char* url, char** _targetId)
{
	char* reply = call(NULL, "Target.createTarget", 60, "{\"url\":\"%s\"}",
		url);
	char* target = string_field(reply, "targetId");
	free(reply);
	if (target == NULL)
		return NULL;
	reply = call(NULL, "Target.attachToTarget", 60,
		"{\"targetId\":\"%s\",\"flatten\":true}", target);
	char* session = string_field(reply, "sessionId");
	free(reply);
	if (_targetId != NULL)
		*_targetId = target;
	else
		free(target);
	return session;
}


//! document.body.innerText of the session's page (NULL: none yet).
static char*
page_text(const char* session)
{
	char* reply = call(session, "Runtime.evaluate", 30,
		"{\"expression\":\"document.body ? document.body.innerText : ''\"}");
	char* text = string_field(reply, "value");
	free(reply);
	return text;
}


static void
print_lines(const char* prefix, const char* text)
{
	const char* line = text;
	while (*line != '\0') {
		const char* end = strchr(line, '\n');
		size_t length = end != NULL ? (size_t)(end - line) : strlen(line);
		if (length > 0)
			printf("%s %.*s\n", prefix, (int)length, line);
		if (end == NULL)
			break;
		line = end + 1;
	}
	fflush(stdout);
}


/*!	The renderers' process IDs, from SystemInfo.getProcessInfo; returns
	how many (at most \a count).
*/
static int
process_pids(const char* type, pid_t* pids, int count)
{
	char* reply = call(NULL, "SystemInfo.getProcessInfo", 30, "{}");
	char key[64];
	snprintf(key, sizeof(key), "\"type\":\"%s\"", type);
	int found = 0;
	const char* at = reply;
	while (at != NULL && found < count
		&& (at = strstr(at, key)) != NULL) {
		// the object's "id" is in the same object, before or after
		const char* open = at;
		while (open > reply && *open != '{')
			open--;
		const char* close = strchr(at, '}');
		const char* id = strstr(open, "\"id\":");
		if (id != NULL && (close == NULL || id < close))
			pids[found++] = atoi(id + 5);
		at += strlen(key);
	}
	free(reply);
	return found;
}


static int
renderer_pids(pid_t* pids, int count)
{
	return process_pids("renderer", pids, count);
}


/*!	Makes the process \a pid's next system call (of the thread \a pid) the
	call \a nr with the arguments -1, 0, 0, 4096 (a descriptor that does not
	exist), and returns what it returned (-errno): which calls a process's
	seccomp-bpf policy lets through (EBADF), turns into an error (EPERM) or
	traps (then "sigsys"). The program sees that result for the call it
	made; with a bad descriptor nothing else happens.
*/
static long
policy_probe(const char* session, pid_t pid, long nr)
{
	if (ptrace(PTRACE_SEIZE, pid, 0, (void*)PTRACE_O_TRACESYSGOOD) != 0)
		return -100000 - errno;
	ptrace(PTRACE_INTERRUPT, pid, 0, 0);
	bool changed = false;
	long result = -200000;
	double deadline = now() + 60;
	double nextNudge = 0;
	int status;
	while (now() < deadline) {
		if (!changed && now() >= nextNudge && session != NULL) {
			send_message(session, "Runtime.evaluate",
				"{\"expression\":\"document.body.style.color = "
				"(Date.now() % 2) ? 'red' : 'blue'\"}");
			nextNudge = now() + 1;
		}
		pid_t waited = waitpid(pid, &status, __WALL | WNOHANG);
		if (waited == 0) {
			usleep(20000);
			continue;
		}
		if (waited < 0 || !WIFSTOPPED(status))
			return -300000;
		int signal = WSTOPSIG(status);
		int deliver = 0;
		if ((status >> 16) != 0) {
			// the interrupt's stop
		} else if (signal == (SIGTRAP | 0x80)) {
			struct __ptrace_syscall_info info;
			memset(&info, 0, sizeof(info));
			ptrace(PTRACE_GET_SYSCALL_INFO, pid, (void*)sizeof(info), &info);
			struct user_regs_struct regs;
			ptrace(PTRACE_GETREGS, pid, 0, &regs);
			if (!changed && info.op == PTRACE_SYSCALL_INFO_ENTRY) {
				regs.orig_rax = nr;
				regs.rdi = (unsigned long)-1;
				regs.rsi = 0;
				regs.rdx = 0;
				regs.r10 = 4096;
				ptrace(PTRACE_SETREGS, pid, 0, &regs);
				changed = true;
			} else if (changed && info.op == PTRACE_SYSCALL_INFO_EXIT) {
				result = (long)regs.rax;
				break;
			}
		} else if (signal == SIGSYS && changed) {
			result = -400000;		// trapped
			deliver = 0;			// not delivered: the call is dropped
			break;
		} else
			deliver = signal;
		ptrace(PTRACE_SYSCALL, pid, 0, (void*)(long)deliver);
	}
	ptrace(PTRACE_DETACH, pid, 0, 0);
	return result;
}


/*!	The "Seccomp:" mode of the thread \a tid (its task status), -1 if the
	line is not shown (Renguin shows it to readers that pass the ptrace read
	check, as this tracer does).
*/
static int
thread_seccomp_mode(pid_t tid)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/task/%d/status", (int)tid,
		(int)tid);
	FILE* file = fopen(path, "re");
	if (file == NULL)
		return -1;
	char line[256];
	int mode = -1;
	while (fgets(line, sizeof(line), file) != NULL) {
		if (strncmp(line, "Seccomp:", 8) == 0)
			mode = atoi(line + 8);
	}
	fclose(file);
	return mode;
}


enum {
	CALL_TRAPPED,		// SIGSYS from the seccomp policy
	CALL_UNFILTERED,	// the call ran: no policy yet (or none trapping it)
	CALL_NONE			// no syscall-enter-stop, or it could not be changed
};


/*!	Makes the renderer \a pid call \a nr from its main thread (see above).
	After the change the thread is resumed with PTRACE_SYSCALL, so that a
	call that runs without SIGSYS shows in its syscall-exit-stop (with a
	result in rax; a trapped call shows its number rolled back there, and
	the SIGSYS follows). A renderer that is still starting has no seccomp
	policy yet (Chromium's renderer engages it in RendererMain, after its
	fork from the zygote; a spare renderer is made ahead of need), so such
	a call runs: the caller tries again, there and in the other renderers
	(chrome.sandbox_sigsys, run 20261204-165953, the new renderer's
	mprotect() during its start).
*/
static int
renderer_forbidden_call(const char* session, pid_t pid, long nr,
	bool deliver)
{
	if (ptrace(PTRACE_SEIZE, pid, 0, (void*)PTRACE_O_TRACESYSGOOD) != 0) {
		printf("INFO seize %d: %s\n", (int)pid, strerror(errno));
		return CALL_NONE;
	}
	ptrace(PTRACE_INTERRUPT, pid, 0, 0);

	bool changed = false;
	int seccompMode = -1;
	int outcome = CALL_NONE;
	int stops = 0;
	double deadline = now() + 30;
	double nextNudge = 0;
	int status;
	while (now() < deadline && outcome == CALL_NONE) {
		if (!changed && now() >= nextNudge) {
			// a script in the page wakes the renderer's main thread
			// (the reply comes from the renderer, so do not wait for it)
			send_message(session, "Runtime.evaluate",
				"{\"expression\":\"1+1\"}");
			nextNudge = now() + 2;
		}
		pid_t waited = waitpid(pid, &status, __WALL | WNOHANG);
		if (waited == 0) {
			usleep(20000);
			continue;
		}
		if (waited < 0 || WIFEXITED(status) || WIFSIGNALED(status)) {
			printf("INFO renderer %d ended during the attempt\n", (int)pid);
			return CALL_NONE;
		}
		if (!WIFSTOPPED(status))
			continue;
		stops++;
		int signal = WSTOPSIG(status);
		int event = status >> 16;
		int pass = 0;
		if (event != 0) {
			// PTRACE_EVENT_STOP (the interrupt, a group stop): go on
		} else if (signal == (SIGTRAP | 0x80)) {
			struct __ptrace_syscall_info info;
			memset(&info, 0, sizeof(info));
			long size = ptrace(PTRACE_GET_SYSCALL_INFO, pid,
				(void*)sizeof(info), &info);
			struct user_regs_struct regs;
			ptrace(PTRACE_GETREGS, pid, 0, &regs);
			if (!changed && size > 0
				&& info.op == PTRACE_SYSCALL_INFO_ENTRY) {
				// fix/seccomp-status-visible: the thread's seccomp mode at
				// the change, as its tracer may read it now
				seccompMode = thread_seccomp_mode(pid);
				printf("INFO renderer %d: changed syscall %llu to %ld "
					"(Seccomp: %d)\n", (int)pid,
					(unsigned long long)regs.orig_rax, nr, seccompMode);
				regs.orig_rax = nr;
				if (ptrace(PTRACE_SETREGS, pid, 0, &regs) != 0) {
					printf("INFO setregs %s\n", strerror(errno));
					break;
				}
				changed = true;
			} else if (changed && size > 0
				&& info.op == PTRACE_SYSCALL_INFO_EXIT
				&& (long long)regs.rax != nr) {
				printf("INFO renderer %d: the call ran without SIGSYS "
					"(result %lld): no seccomp policy yet\n", (int)pid,
					(long long)regs.rax);
				if (seccompMode == 2) {
					// the gap the review of #111 named: a thread already
					// in filter mode whose changed call ran: a hole
					printf("RESULT unfiltered_with_seccomp %d\n", (int)pid);
				} else if (seccompMode < 0) {
					// review of #113: without the thread's Seccomp: line
					// (not shown to this tracer, or the status unreadable)
					// a call that ran cannot be told from a hole; Renguin
					// shows it to a tracer, so this is a failure
					printf("RESULT unfiltered_seccomp_unknown %d\n",
						(int)pid);
				}
				outcome = CALL_UNFILTERED;
			}
		} else if (signal == SIGSYS && changed) {
			siginfo_t info;
			memset(&info, 0, sizeof(info));
			ptrace(PTRACE_GETSIGINFO, pid, 0, &info);
			printf("RESULT sigsys code %d syscall %d arch %#x errno %d\n",
				info.si_code, info.si_syscall, info.si_arch, info.si_errno);
			outcome = CALL_TRAPPED;
			pass = deliver ? SIGSYS : 0;
		} else
			pass = signal;
		fflush(stdout);
		if (outcome != CALL_NONE) {
			// a trapped renderer is left to Chromium's handler
			ptrace(PTRACE_DETACH, pid, 0, (void*)(long)pass);
			break;
		}
		ptrace(PTRACE_SYSCALL, pid, 0, (void*)(long)pass);
	}
	if (outcome == CALL_NONE) {
		printf("INFO renderer %d: no SIGSYS and no result (changed %d, %d "
			"stops)\n", (int)pid, changed, stops);
		ptrace(PTRACE_DETACH, pid, 0, 0);
	}
	fflush(stdout);
	return outcome;
}


//! Whether \a pid is gone within 10 s (Chromium's handler ended it).
static bool
renderer_gone(pid_t pid)
{
	for (int i = 0; i < 100; i++) {
		char path[64];
		snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
		if (access(path, F_OK) != 0)
			return true;
		usleep(100000);
	}
	return false;
}


int
main(int argc, char** argv)
{
	if (argc < 5) {
		fprintf(stderr, "usage: %s <chromium> <user data dir> <syscall nr> "
			"<page URL> [flags...]\n", argv[0]);
		return 64;
	}
	const char* chromium = argv[1];
	long nr = strtol(argv[3], NULL, 0);
	const char* page = argv[4];

	int toChrome[2], fromChrome[2];
	if (pipe(toChrome) != 0 || pipe(fromChrome) != 0)
		return 1;
	char userDataDir[512];
	snprintf(userDataDir, sizeof(userDataDir), "--user-data-dir=%s", argv[2]);
	pid_t browser = fork();
	if (browser == 0) {
		dup2(toChrome[0], 3);
		dup2(fromChrome[1], 4);
		for (int fd = 5; fd < 64; fd++)
			close(fd);
		char* args[64];
		int count = 0;
		args[count++] = (char*)chromium;
		// (RG_PROBE_WINDOW: in a window, as a user starts it, for the
		// diagnostics of 2b)
		if (getenv("RG_PROBE_WINDOW") == NULL)
			args[count++] = "--headless";
		args[count++] = "--remote-debugging-pipe";
		args[count++] = "--no-first-run";
		args[count++] = userDataDir;
		for (int i = 5; i < argc && count < 62; i++)
			args[count++] = argv[i];
		args[count++] = "about:blank";
		args[count] = NULL;
		execv(chromium, args);
		_exit(127);
	}
	close(toChrome[0]);
	close(fromChrome[1]);
	sToChrome = toChrome[1];
	sFromChrome = fromChrome[0];
	signal(SIGPIPE, SIG_IGN);

	// 1. chrome://sandbox (its script fills the table once loaded)
	char* session = open_page("chrome://sandbox", NULL);
	printf("RESULT sandbox_page %s\n", session != NULL ? "open" : "none");
	char* text = NULL;
	for (int i = 0; session != NULL && i < 60; i++) {
		free(text);
		text = page_text(session);
		if (text != NULL && strstr(text, "sandboxed") != NULL)
			break;
		sleep(1);
	}
	if (text != NULL)
		print_lines("SANDBOX", text);
	free(text);
	fflush(stdout);

	// 2. a renderer's forbidden call
	if (nr >= 0) {
		pid_t before[32];
		int countBefore = renderer_pids(before, 32);
		char* pageSession = open_page(page, NULL);
		text = NULL;
		for (int i = 0; pageSession != NULL && i < 60; i++) {
			free(text);
			text = page_text(pageSession);
			if (text != NULL && strstr(text, "renguin-chromium-ok") != NULL)
				break;
			sleep(1);
		}
		printf("RESULT page %s\n", text != NULL ? text : "(none)");
		free(text);
		pid_t after[32];
		int countAfter = renderer_pids(after, 32);
		printf("RESULT renderers %d before, %d after\n", countBefore,
			countAfter);
		// The renderers, the ones made since the page opened last (one of
		// them may be a spare renderer still starting, without its policy
		// yet). Up to three rounds, 2 s apart; a renderer whose call ran
		// unfiltered is tried again in the next round, and must trap then
		// (it has engaged its policy meanwhile): every renderer that took
		// part ends trapped, or the check fails.
		pid_t order[32];
		int count = 0;
		for (int pass = 0; pass < 2; pass++) {
			for (int i = 0; i < countAfter; i++) {
				bool old = false;
				for (int j = 0; j < countBefore; j++)
					old |= after[i] == before[j];
				if (old == (pass == 0))
					order[count++] = after[i];
			}
		}
		int unfilteredLeft = 0;
		pid_t trappedPid = -1;
		bool unfiltered[32] = {};
		for (int round = 0; round < 3 && pageSession != NULL; round++) {
			if (round > 0)
				sleep(2);
			for (int i = 0; i < count; i++) {
				if (trappedPid > 0 && !unfiltered[i])
					continue;
				// the first trap is delivered (Chromium's handler ends that
				// renderer); a re-check of an earlier unfiltered one is not
				bool deliver = trappedPid < 0;
				int outcome = renderer_forbidden_call(pageSession, order[i],
					nr, deliver);
				if (outcome == CALL_UNFILTERED)
					unfiltered[i] = true;
				else if (outcome == CALL_TRAPPED) {
					if (unfiltered[i]) {
						printf("INFO renderer %d traps now: it was still "
							"starting before\n", (int)order[i]);
						unfiltered[i] = false;
					}
					if (trappedPid < 0) {
						trappedPid = order[i];
						printf("RESULT renderer %d\n", (int)trappedPid);
					}
				}
			}
			unfilteredLeft = 0;
			for (int i = 0; i < count; i++)
				unfilteredLeft += unfiltered[i] ? 1 : 0;
			if (trappedPid > 0 && unfilteredLeft == 0)
				break;
		}
		if (trappedPid < 0)
			printf("RESULT sigsys none\n");
		else {
			printf("RESULT renderer_end %s\n", renderer_gone(trappedPid)
				? "gone" : "running");
		}
		printf("RESULT unfiltered_left %d\n", unfilteredLeft);
		fflush(stdout);
	}

	// 2b. (diagnostics) which calls a process type's policy allows:
	// RG_PROBE_POLICY="<type>:<nr>[,<type>:<nr>...]", e.g. "GPU:285"
	const char* policy = getenv("RG_PROBE_POLICY");
	if (policy != NULL) {
		char* list = strdup(policy);
		char* save = NULL;
		char* session = open_page("file:///opt/renguin-data/chrome/index.html",
			NULL);
		for (char* item = strtok_r(list, ",", &save); item != NULL;
				item = strtok_r(NULL, ",", &save)) {
			char* colon = strchr(item, ':');
			if (colon == NULL)
				continue;
			*colon = '\0';
			pid_t pids[8];
			int count = process_pids(item, pids, 8);
			long result = count > 0
				? policy_probe(session, pids[0], strtol(colon + 1, NULL, 0))
				: -500000;
			printf("RESULT policy %s %s %ld\n", item, colon + 1, result);
			fflush(stdout);
		}
		free(list);
	}

	// 3. the browser ends as a session ending would end it
	call(NULL, "Browser.close", 10, "{}");
	close(sToChrome);
	int status = 0;
	for (int i = 0; i < 300; i++) {
		if (waitpid(browser, &status, WNOHANG) == browser)
			break;
		if (i == 200)
			kill(browser, SIGTERM);
		usleep(100000);
	}
	printf("RESULT browser_end %s %d\n",
		WIFSIGNALED(status) ? "signal" : "exit",
		WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
	return 0;
}

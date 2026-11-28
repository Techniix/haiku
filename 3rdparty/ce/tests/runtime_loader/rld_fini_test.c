/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	The runtime loader runs each image's term functions once, also when a
	term function dlclose()s a library while the program exits (Renga
	fix/rld-fini-order). Before, terminate_program() ran the term functions
	of every image from a list made in advance, and a dlclose() from one of
	them ran those of the images it unloaded a second time: sdl2-compat's
	destructor closes libSDL3, so libglvnd's libGL and libEGL finalizers
	ran twice and libGLdispatch stopped in the debugger ("clientRefcount >
	0", sdl3_gamepad.sdl2_child on Mesa 26 with libglvnd).

	Libraries (rld_fini_lib.c): A, dlopen()ed here, dlopen()s B in its
	constructor and dlclose()s it in its destructor; B needs C. Each
	destructor appends its letter to a log file. Children:

	exit      dlopen(A), exit(0): the destructors run from exit()
	dlclose   dlopen(A), dlclose(A), exit(0): from dlclose()

	Checks per child: it exited with 0 (no crash or debugger), and each of
	A, B and C wrote its letter exactly once, B before C (a library's
	finalizers before those of the library it needs).

	fix/rld-tls-hardening: D, dlopen()ed, needs E; D's destructor first
	calls a hook of the test. Children (all exit(0) from the main thread),
	each checked for its exit status and its exact log:

	busy_dlclose  another thread dlclose()s D; the hook releases the main
	              thread, which calls exit(), and sleeps 300 ms. exit()
	              waits for the dlclose() in progress (glibc does too):
	              "DE". Before, the team ended in the middle of D's
	              destructor and E's never ran: "".
	join_loader   from exit(), the hook starts a thread that dlopen()s,
	              uses and dlclose()s C, and joins it: "CJDE". This guards
	              against holding the runtime_loader lock across the term
	              functions, which would deadlock here (the child's alarm
	              ends it after 20 s).
	fork_dlclose  from exit(), the hook fork()s; the child dlopen()s and
	              dlclose()s C and logs whether C's image is gone ("u") or
	              still there ("m"), the parent logs "F" when that child
	              exited with 0: "CuFDE". Before, the fork()ed child kept
	              the exit's global flag and never unmapped on dlclose():
	              "CmFDE".

	Output format: see 3rdparty/ce/README.md.
*/

#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <OS.h>
#include <image.h>
#include <pthread.h>


#define SUITE "rld_fini"

static int sFailures = 0;


static void
report(const char* name, int pass, const char* format, ...)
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


static void
log_letter(char letter)
{
	const char* path = getenv("RLD_FINI_LOG");
	if (path == NULL)
		return;
	int fd = open(path, O_WRONLY | O_APPEND | O_CREAT, 0644);
	if (fd < 0)
		return;
	write(fd, &letter, 1);
	close(fd);
}


static int
image_loaded(const char* name)
{
	image_info info;
	int32 cookie = 0;
	while (get_next_image_info(B_CURRENT_TEAM, &cookie, &info) == B_OK) {
		if (strstr(info.name, name) != NULL)
			return 1;
	}
	return 0;
}


static sem_id sHookSem = -1;


static void
hook_busy(void)
{
	release_sem(sHookSem);
	snooze(300000);
}


static void*
use_library_c(void* unused)
{
	(void)unused;
	void* c = dlopen("librld_fini_c.so", RTLD_NOW | RTLD_LOCAL);
	if (c == NULL)
		return (void*)1;
	int (*value)(void) = (int (*)(void))dlsym(c, "rld_fini_c_value");
	int ok = value != NULL && value() == 3;
	dlclose(c);
	return ok ? NULL : (void*)2;
}


static void
hook_join(void)
{
	pthread_t thread;
	void* result = (void*)3;
	if (pthread_create(&thread, NULL, use_library_c, NULL) == 0)
		pthread_join(thread, &result);
	if (result == NULL)
		log_letter('J');
}


static void
hook_fork(void)
{
	pid_t pid = fork();
	if (pid == 0) {
		int ok = use_library_c(NULL) == NULL;
		log_letter(image_loaded("librld_fini_c.so") ? 'm' : 'u');
		_exit(ok ? 0 : 1);
	}
	int status = 0;
	if (pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status)
		&& WEXITSTATUS(status) == 0) {
		log_letter('F');
	}
}


static void*
dlclose_thread(void* handle)
{
	dlclose(handle);
	return NULL;
}


static int
child_d(const char* mode)
{
	alarm(20);
		// a deadlock in exit() ends the child with SIGALRM
	void* d = dlopen("librld_fini_d.so", RTLD_NOW | RTLD_LOCAL);
	if (d == NULL) {
		fprintf(stderr, "dlopen: %s\n", dlerror());
		return 3;
	}
	int (*value)(void) = (int (*)(void))dlsym(d, "rld_fini_d_value");
	void (*setHook)(void (*)(void))
		= (void (*)(void (*)(void)))dlsym(d, "rld_fini_d_set_hook");
	if (value == NULL || value() != 9 || setHook == NULL)
		return 4;

	if (strcmp(mode, "busy_dlclose") == 0) {
		sHookSem = create_sem(0, "rld_fini hook");
		setHook(hook_busy);
		pthread_t thread;
		if (pthread_create(&thread, NULL, dlclose_thread, d) != 0)
			return 5;
		acquire_sem(sHookSem);
			// D's destructor runs in the other thread's dlclose() now
	} else if (strcmp(mode, "join_loader") == 0)
		setHook(hook_join);
	else if (strcmp(mode, "fork_dlclose") == 0)
		setHook(hook_fork);
	else
		return 6;
	exit(0);
}


static int
child(const char* mode)
{
	if (strcmp(mode, "exit") != 0 && strcmp(mode, "dlclose") != 0)
		return child_d(mode);

	void* a = dlopen("librld_fini_a.so", RTLD_NOW | RTLD_LOCAL);
	if (a == NULL) {
		fprintf(stderr, "dlopen: %s\n", dlerror());
		return 3;
	}
	int (*value)(void) = (int (*)(void))dlsym(a, "rld_fini_a_value");
	if (value == NULL || value() != 6)
		return 4;
	if (strcmp(mode, "dlclose") == 0)
		dlclose(a);
	exit(0);
}


static int
count(const char* text, char letter)
{
	int n = 0;
	for (; *text != '\0'; text++)
		n += *text == letter;
	return n;
}


/*!	Runs the child \a mode, reports its exit status, and leaves its log
	in \a log.
*/
static void
run_child(const char* self, const char* mode, char* log, size_t logSize)
{
	char logPath[64];
	snprintf(logPath, sizeof(logPath), "/tmp/rld_fini_%s.log", mode);
	unlink(logPath);

	pid_t pid = fork();
	if (pid == 0) {
		setenv("RLD_FINI_LOG", logPath, 1);
		execl(self, self, "--child", mode, (char*)NULL);
		_exit(127);
	}
	int status = 0;
	waitpid(pid, &status, 0);

	log[0] = '\0';
	int fd = open(logPath, O_RDONLY);
	if (fd >= 0) {
		ssize_t length = read(fd, log, logSize - 1);
		log[length > 0 ? length : 0] = '\0';
		close(fd);
	}
	unlink(logPath);

	char name[64];
	snprintf(name, sizeof(name), "%s.exit_status", mode);
	report(name, WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"%s %d", WIFEXITED(status) ? "exit" : "signal",
		WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status));
}


static void
run_log_case(const char* self, const char* mode, const char* expected,
	const char* what)
{
	char log[64];
	run_child(self, mode, log, sizeof(log));

	char name[64];
	snprintf(name, sizeof(name), "%s.log", mode);
	report(name, strcmp(log, expected) == 0, "%s: log \"%s\" (want \"%s\")",
		what, log, expected);
}


static void
run_case(const char* self, const char* mode)
{
	char log[64];
	run_child(self, mode, log, sizeof(log));

	char name[64];
	snprintf(name, sizeof(name), "%s.once", mode);
	report(name, count(log, 'A') == 1 && count(log, 'B') == 1
			&& count(log, 'C') == 1,
		"finalizer log \"%s\" (want A, B and C once each)", log);

	const char* b = strchr(log, 'B');
	const char* c = strchr(log, 'C');
	snprintf(name, sizeof(name), "%s.order", mode);
	report(name, b != NULL && c != NULL && b < c,
		"finalizer log \"%s\" (want B before C)", log);
}


int
main(int argc, char** argv)
{
	if (argc >= 3 && strcmp(argv[1], "--child") == 0)
		return child(argv[2]);

	printf("CE-SUITE " SUITE " START\n");
	fflush(stdout);
	run_case(argv[0], "exit");
	run_case(argv[0], "dlclose");
	run_log_case(argv[0], "busy_dlclose", "DE",
		"exit() while another thread's dlclose() runs D's destructor");
	run_log_case(argv[0], "join_loader", "CJDE",
		"a destructor run by exit() joins a thread that uses dlopen()");
	run_log_case(argv[0], "fork_dlclose", "CuFDE",
		"a child fork()ed from a destructor run by exit() dlclose()s");
	printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
	fflush(stdout);
	return sFailures == 0 ? 0 : 1;
}

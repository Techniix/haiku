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


static int
child(const char* mode)
{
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


static void
run_case(const char* self, const char* mode)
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

	char log[64] = "";
	int fd = open(logPath, O_RDONLY);
	if (fd >= 0) {
		ssize_t length = read(fd, log, sizeof(log) - 1);
		log[length > 0 ? length : 0] = '\0';
		close(fd);
	}
	unlink(logPath);

	char name[64];
	snprintf(name, sizeof(name), "%s.exit_status", mode);
	report(name, WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"%s %d", WIFEXITED(status) ? "exit" : "signal",
		WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status));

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
	printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
	fflush(stdout);
	return sFailures == 0 ? 0 : 1;
}

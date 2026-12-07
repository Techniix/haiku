/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * execve from an i386 program (batch 18, roadmap R13b PR 3), without
 * libc: argv and envp are arrays of 32-bit pointers. Run with no
 * arguments, it checks the errors, then executes itself with two
 * arguments and two environment strings; the new image checks them,
 * says "exec", and executes the x86-64 "hello" next to it (exit 42,
 * "hello"), which shows that an i386 program may start a 64-bit one.
 */

#include "sys32.h"

static char sPath[256];

void
start(unsigned long* stack)
{
	int argc = (int)stack[0];
	char** argv = (char**)(stack + 1);
	char** envp = argv + argc + 1;

	if (argc == 1) {
		/* a bad array, then a bad string in a good array: EFAULT */
		if (call3(NR_execve, argv[0], 16, 0) != -14) {
			say("array: FAIL");
			quit(1);
		}
		u32 bad[3] = { (u32)argv[0], 16, 0 };
		if (call3(NR_execve, argv[0], bad, 0) != -14) {
			say("string: FAIL");
			quit(1);
		}
		say("errors");
		u32 args[4] = { (u32)argv[0], (u32)"second", (u32)"third word", 0 };
		u32 env[3] = { (u32)"K=v", (u32)"L=w", 0 };
		long result = call3(NR_execve, argv[0], args, env);
		check("execve", result == 0 ? 99 : (int)result);
		quit(1);
	}

	if (argc != 3 || !same(argv[1], "second") || !same(argv[2], "third word")
		|| envp[0] == NULL || !same(envp[0], "K=v") || !same(envp[1], "L=w")
		|| envp[2] != NULL) {
		say("exec: FAIL");
		quit(1);
	}
	say("exec");

	/* the x86-64 "hello" beside this program */
	unsigned n = length(argv[0]);
	int slash = -1;
	for (unsigned i = 0; i < n && i < sizeof(sPath) - 8; i++) {
		sPath[i] = argv[0][i];
		if (argv[0][i] == '/')
			slash = i;
	}
	memcpy(sPath + slash + 1, "hello", 6);
	u32 args[2] = { (u32)sPath, 0 };
	long result = call3(NR_execve, sPath, args, 0);
	check("hello", result == 0 ? 99 : (int)result);
	quit(1);
}

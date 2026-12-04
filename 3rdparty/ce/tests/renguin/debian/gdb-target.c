/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * The program renguin_test's ladder.gdb debugs (batch 17, R7): the Debian
 * root's gdb sets a breakpoint in add(), steps a line, prints a local and
 * shows the backtrace. Built with -O0 -g, static and not PIE, so that gdb
 * needs neither the dynamic loader's link map nor the program's auxv.
 */

#include <stdio.h>


__attribute__((noinline)) static int
add(int a, int b)
{
	int sum = a + b;
	return sum;
}


int
main(void)
{
	int total = add(2, 3);
	printf("total %d\n", total);
	return 0;
}

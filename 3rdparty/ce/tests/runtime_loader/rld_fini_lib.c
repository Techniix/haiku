/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	The three libraries of rld_fini_test, built from this file with
	RLD_FINI_LIB_A, RLD_FINI_LIB_B or RLD_FINI_LIB_C defined:

	A  dlopen()ed by the test; its constructor dlopen()s B, its destructor
	   dlclose()s B (as sdl2-compat does with libSDL3)
	B  needs C (DT_NEEDED)
	C  a dependency only
	D  needs E; its destructor first calls a hook the test sets (the test
	   waits, forks or starts a thread there), then logs
	E  a dependency only

	Each destructor appends its letter to the file named by RLD_FINI_LOG.
*/

#include <dlfcn.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(RLD_FINI_LIB_A)
#	define RLD_FINI_LIB 'A'
#elif defined(RLD_FINI_LIB_B)
#	define RLD_FINI_LIB 'B'
#elif defined(RLD_FINI_LIB_D)
#	define RLD_FINI_LIB 'D'
#elif defined(RLD_FINI_LIB_E)
#	define RLD_FINI_LIB 'E'
#else
#	define RLD_FINI_LIB 'C'
#endif

int rld_fini_a_value(void);
int rld_fini_b_value(void);
int rld_fini_c_value(void);
int rld_fini_d_value(void);
int rld_fini_e_value(void);
void rld_fini_d_set_hook(void (*hook)(void));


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


#if RLD_FINI_LIB == 'C'

int
rld_fini_c_value(void)
{
	return 3;
}

#elif RLD_FINI_LIB == 'B'

int
rld_fini_b_value(void)
{
	return rld_fini_c_value() + 2;
}

#elif RLD_FINI_LIB == 'A'

static void* sLibraryB = NULL;

__attribute__((constructor)) static void
rld_fini_a_init(void)
{
	sLibraryB = dlopen("librld_fini_b.so", RTLD_NOW | RTLD_LOCAL);
}


int
rld_fini_a_value(void)
{
	if (sLibraryB == NULL)
		return -1;
	int (*value)(void) = (int (*)(void))dlsym(sLibraryB, "rld_fini_b_value");
	return value != NULL ? value() + 1 : -2;
}

#elif RLD_FINI_LIB == 'E'

int
rld_fini_e_value(void)
{
	return 5;
}

#elif RLD_FINI_LIB == 'D'

static void (*sHook)(void) = NULL;


void
rld_fini_d_set_hook(void (*hook)(void))
{
	sHook = hook;
}


int
rld_fini_d_value(void)
{
	return rld_fini_e_value() + 4;
}

#endif


__attribute__((destructor)) static void
rld_fini_destructor(void)
{
#if RLD_FINI_LIB == 'D'
	if (sHook != NULL)
		sHook();
#endif
	log_letter(RLD_FINI_LIB);
#if RLD_FINI_LIB == 'A'
	if (sLibraryB != NULL)
		dlclose(sLibraryB);
#endif
}

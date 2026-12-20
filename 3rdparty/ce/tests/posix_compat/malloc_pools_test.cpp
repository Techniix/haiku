/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	The heap's pools (RenkuOS import, relay M-22 a: Renku #1034, after
	upstream Haiku 13af6e77f2; the test from Renku #697):

	  malloc_pools.fork_threaded_init  heap_fork_threaded_init_test (built
	                    as heap_fork_threaded_init_check), 1000 rounds of
	                    fork() racing the heap's switch to multi-threaded
	                    mode (before 13af6e77f2: rounds stop on "mutex was
	                    not actually locked!")
	  malloc_pools.options_junk  a child with MALLOC_OPTIONS=JJ gets a large
	                    allocation filled with 0xdb, the junk OpenBSD's
	                    malloc writes at junk level 2 (before #1034: the
	                    environment was never read)
	  malloc_pools.options_default  without MALLOC_OPTIONS the same
	                    allocation is not junk-filled (Haiku's default stays
	                    junk level 0)
	  malloc_pools.threads  32 threads allocate and free mixed sizes for
	                    2 s while the main thread forks; every block keeps
	                    its contents, every child exits cleanly (the 16
	                    pools and their padded locks under load); the
	                    detail gives the operations per second, for
	                    information only
*/


#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <OS.h>
#include <String.h>


#define SUITE "malloc_pools"

static const char* kForkCheck
	= "/boot/system/non-packaged/bin/heap_fork_threaded_init_check 1000 2>&1";
static const char* kSelf
	= "/boot/system/non-packaged/bin/ce-tests/malloc_pools_test";
static const size_t kLargeSize = 256 * 1024;
static const int kThreads = 32;
static const bigtime_t kStressTime = 2000000;

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[512];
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


//!	Runs \a command; its output, on one line, and its exit code.
static int
run(const char* command, BString& output)
{
	FILE* pipe = popen(command, "r");
	if (pipe != NULL) {
		char buffer[1024];
		size_t bytes;
		while ((bytes = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
			output.Append(buffer, bytes);
	}
	int status = pipe != NULL ? pclose(pipe) : -1;
	output.ReplaceAll('\n', ' ');
	output.Trim();
	return status >= 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}


static BString
shown(const BString& output)
{
	if (output.Length() <= 300)
		return output;
	BString end;
	output.CopyInto(end, output.Length() - 300, 300);
	return BString("...") << end;
}


/*!	The child for the options checks: one large allocation, the share of
	its bytes that are 0xdb, in percent, printed.
*/
static int
junk_child()
{
	unsigned char* block = (unsigned char*)malloc(kLargeSize);
	if (block == NULL)
		return 2;
	size_t junk = 0;
	for (size_t i = 0; i < kLargeSize; i++) {
		if (block[i] == 0xdb)
			junk++;
	}
	printf("%d\n", (int)(junk * 100 / kLargeSize));
	free(block);
	return 0;
}


//!	The junk share a child sees, with \a options as MALLOC_OPTIONS or none.
static int
junk_share(const char* options, BString& output)
{
	BString command;
	if (options != NULL)
		command << "MALLOC_OPTIONS=" << options << " ";
	else
		command << "unset MALLOC_OPTIONS; ";
	command << kSelf << " --junk 2>&1";
	int exitCode = run(command.String(), output);
	return exitCode == 0 ? atoi(output.String()) : -1;
}


// #pragma mark - threads


static volatile bool sStop;
static int64 sOperations;
static int32 sCorrupted;


static void*
stress(void* cookie)
{
	uint32 seed = (uint32)(addr_t)cookie * 2654435761u;
	enum { kSlots = 64 };
	struct { unsigned char* block; size_t size; unsigned char fill; }
		slots[kSlots] = {};
	int64 operations = 0;
	while (!sStop) {
		seed = seed * 1103515245 + 12345;
		int slot = (seed >> 8) % kSlots;
		if (slots[slot].block != NULL) {
			for (size_t i = 0; i < slots[slot].size; i += 61) {
				if (slots[slot].block[i] != slots[slot].fill) {
					atomic_add(&sCorrupted, 1);
					break;
				}
			}
			free(slots[slot].block);
			slots[slot].block = NULL;
		} else {
			static const size_t kSizes[] = { 8, 24, 64, 200, 1000, 4000,
				20000, 70000 };
			size_t size = kSizes[(seed >> 16) % 8];
			slots[slot].block = (unsigned char*)malloc(size);
			if (slots[slot].block != NULL) {
				slots[slot].size = size;
				slots[slot].fill = (unsigned char)(seed >> 24);
				memset(slots[slot].block, slots[slot].fill, size);
			}
		}
		operations++;
	}
	for (int i = 0; i < kSlots; i++)
		free(slots[i].block);
	atomic_add64(&sOperations, operations);
	return NULL;
}


static void
check_threads()
{
	pthread_t threads[kThreads];
	int started = 0;
	for (int i = 0; i < kThreads; i++) {
		if (pthread_create(&threads[i], NULL, stress, (void*)(addr_t)(i + 1))
				== 0) {
			started++;
		}
	}

	bigtime_t start = system_time();
	int forks = 0;
	int badChildren = 0;
	while (system_time() - start < kStressTime) {
		pid_t child = fork();
		if (child == 0) {
			// the child's heap must work after the fork
			void* block = malloc(1000);
			free(block);
			_exit(block != NULL ? 0 : 1);
		}
		if (child < 0) {
			badChildren++;
			break;
		}
		int status = 0;
		if (waitpid(child, &status, 0) != child || !WIFEXITED(status)
			|| WEXITSTATUS(status) != 0) {
			badChildren++;
		}
		forks++;
		snooze(20000);
	}
	sStop = true;
	for (int i = 0; i < started; i++)
		pthread_join(threads[i], NULL);
	double seconds = (system_time() - start) / 1e6;

	report("threads", started == kThreads && sCorrupted == 0
			&& badChildren == 0 && forks > 10,
		"%d of %d threads, %d forks (%d bad children), %" B_PRId32
		" corrupted blocks (want 0); %.0f operations per second over %.1f s "
		"on %" B_PRIu32 " CPUs (information only)", started, kThreads, forks,
		badChildren, sCorrupted, sOperations / seconds, seconds,
		[]() { system_info info; get_system_info(&info);
			return info.cpu_count; }());
}


int
main(int argc, char** argv)
{
	if (argc > 1 && strcmp(argv[1], "--junk") == 0)
		return junk_child();

	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	BString output;
	bigtime_t start = system_time();
	int exitCode = run(kForkCheck, output);
	report("fork_threaded_init", exitCode == 0 && output.FindFirst("PASS") >= 0
			&& output.FindFirst("FAIL") < 0,
		"exit %d (want 0) after %.1f s: %s", exitCode,
		(system_time() - start) / 1e6, shown(output).String());

	BString junkOutput;
	int junk = junk_share("JJ", junkOutput);
	report("options_junk", junk >= 95,
		"MALLOC_OPTIONS=JJ: %d%% of a %zu KiB block is 0xdb (want at least "
		"95); output: %s", junk, kLargeSize / 1024,
		shown(junkOutput).String());

	BString plainOutput;
	int plain = junk_share(NULL, plainOutput);
	report("options_default", plain >= 0 && plain < 5,
		"no MALLOC_OPTIONS: %d%% of the block is 0xdb (want below 5); "
		"output: %s", plain, shown(plainOutput).String());

	check_threads();

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

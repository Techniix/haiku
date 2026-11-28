/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Thread-local storage (__thread / thread_local) in threads on the
	kernel's stacks and on stacks of the program's own
	(pthread_attr_setstack(), as OpenCE runs its game threads), for the
	program itself, a DT_NEEDED library and libraries loaded with dlopen()
	before and after the threads started.

	Found 2026-11-28 (batch 15, Mesa 26.3 with LLVM 21): llvmpipe crashed in
	LLVM's timeTraceProfilerBegin() on a non-null TimeTraceProfilerInstance
	(a zero-initialised thread_local) in sdl3_gamepad's OpenCE check, once
	in about ten processes. The runtime_loader's dynamic TLS handed a
	thread the block of an unloaded library for the library that reused its
	slot, and threads created after any dlclose() lost the blocks of later
	libraries on their next TLS access.

	  tls.slots_cleared      tls_allocate()'d slots are NULL in a new
	                         thread (the program's stack memory is 0xa5)
	  tls.initial_values     .tdata values and zeroed .tbss of the program,
	                         the DT_NEEDED library and an early dlopen()ed one
	  tls.dlopen_after_start the same for a library loaded after the threads
	                         started
	  tls.isolation          every thread has its own blocks: distinct
	                         addresses, its values intact after all wrote
	  tls.slot_reuse         a thread used library A's TLS, A was unloaded,
	                         the thread used TLS again, library B took A's
	                         slot: the thread sees B's values, not A's block
	  tls.after_unload       a thread started after a dlclose() keeps what
	                         it wrote to a library loaded after that unload
	  tls.concurrent_dlopen  threads starting and using TLS while another
	                         thread loads and unloads TLS libraries
	Each check runs for both kinds of thread.

	fix/rld-tls-hardening, in child processes:
	  tls.concurrent_churn   28 copies of one library (distinct TLS
	                         modules, the templates grow 8 -> 16 -> 32):
	                         two threads load and unload them all while
	                         four threads dlopen() them and use their TLS,
	                         and new threads make first accesses; each
	                         access sees the initial contents or what that
	                         thread last wrote, never another module's
	  tls.signal_slow_path   a SIGUSR1 handler that uses the TLS of the 28
	                         modules, sent to new threads in the middle of
	                         their first accesses (the slow path)
	  tls.fresh_many_modules a new team loads the 28 modules, then new
	                         threads make their first accesses: the
	                         runtime_loader heap's realloc() never grew the
	                         heap, so a thread's vector stopped growing and
	                         get_tls_address() returned NULL (found by the
	                         first version of signal_slow_path)
	A CE-INFO line gives the cost of the fast and the slow path.
*/


#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <OS.h>
#include <TLS.h>
#include <image.h>


#define SUITE "thread_tls"

static int sFailures = 0;

static const size_t kStackSize = 256 * 1024;
static const unsigned char kStackPattern = 0xa5;
static const int kThreadsPerKind = 4;

static const unsigned kMainInitial = 0x4d41494e;
static __thread unsigned sMainValue = kMainInitial;
static __thread unsigned char sMainZeroes[128];

extern "C" {
unsigned* tls_needed_value_address(void);
unsigned char* tls_needed_zeroes_address(void);
unsigned tls_needed_zeroes_size(void);
}


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[400];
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


// #pragma mark - modules


struct Module {
	const char*		name;
	unsigned		initial;
	void*			handle;
	unsigned*		(*value)(void);
	unsigned char*	(*zeroes)(void);
	unsigned		(*size)(void);
};


static unsigned*
main_value()
{
	return &sMainValue;
}


static unsigned char*
main_zeroes()
{
	return sMainZeroes;
}


static unsigned
main_size()
{
	return sizeof(sMainZeroes);
}


static Module sMain = { "program", kMainInitial, NULL, main_value,
	main_zeroes, main_size };
static Module sNeeded = { "DT_NEEDED", 0x4e454544, NULL,
	tls_needed_value_address, tls_needed_zeroes_address,
	tls_needed_zeroes_size };
static Module sEarly = { "early", 0x4541524c, NULL, NULL, NULL, NULL };
static Module sLate = { "late", 0x4c415445, NULL, NULL, NULL, NULL };
static Module sGone = { "gone", 0x474f4e45, NULL, NULL, NULL, NULL };
static Module sReuse = { "reuse", 0x52455553, NULL, NULL, NULL, NULL };


static bool
load(Module& module)
{
	char path[64];
	snprintf(path, sizeof(path), "libthread_tls_%s.so", module.name);
	module.handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	if (module.handle == NULL) {
		report("load", false, "dlopen(%s): %s", path, dlerror());
		return false;
	}
	char symbol[64];
	snprintf(symbol, sizeof(symbol), "tls_%s_value_address", module.name);
	module.value = (unsigned* (*)(void))dlsym(module.handle, symbol);
	snprintf(symbol, sizeof(symbol), "tls_%s_zeroes_address", module.name);
	module.zeroes = (unsigned char* (*)(void))dlsym(module.handle, symbol);
	snprintf(symbol, sizeof(symbol), "tls_%s_zeroes_size", module.name);
	module.size = (unsigned (*)(void))dlsym(module.handle, symbol);
	if (module.value == NULL || module.zeroes == NULL || module.size == NULL) {
		report("load", false, "dlsym in %s failed", path);
		return false;
	}
	return true;
}


static void
unload(Module& module)
{
	dlclose(module.handle);
	module.handle = NULL;
	module.value = NULL;
	module.zeroes = NULL;
	module.size = NULL;
}


/*!	Checks the calling thread's TLS of \a module for its initial contents.
	Returns NULL or a description of the first difference (in \a buffer).
*/
static const char*
check_initial(const Module& module, char* buffer, size_t bufferSize)
{
	unsigned value = *module.value();
	if (value != module.initial) {
		snprintf(buffer, bufferSize, "%s: .tdata value 0x%x, want 0x%x",
			module.name, value, module.initial);
		return buffer;
	}
	unsigned char* zeroes = module.zeroes();
	for (unsigned i = 0; i < module.size(); i++) {
		if (zeroes[i] != 0) {
			snprintf(buffer, bufferSize, "%s: .tbss byte %u is 0x%02x",
				module.name, i, zeroes[i]);
			return buffer;
		}
	}
	return NULL;
}


// #pragma mark - threads


enum ThreadKind {
	KIND_KERNEL_STACK = 0,
	KIND_OWN_STACK,
	KIND_COUNT
};

static const char* const kKindNames[KIND_COUNT] = {
	"kernel stack", "own stack"
};


struct Thread {
	pthread_t	thread;
	void*		stack;
	bool		started;
};


static bool
start_thread(Thread& thread, ThreadKind kind, void* (*function)(void*),
	void* data)
{
	pthread_attr_t attributes;
	pthread_attr_init(&attributes);
	thread.stack = NULL;
	if (kind == KIND_OWN_STACK) {
		// As OpenCE does: memory from malloc(), here with a pattern in it.
		thread.stack = malloc(kStackSize);
		memset(thread.stack, kStackPattern, kStackSize);
		pthread_attr_setstack(&attributes, thread.stack, kStackSize);
	}
	thread.started = pthread_create(&thread.thread, &attributes, function,
		data) == 0;
	pthread_attr_destroy(&attributes);
	return thread.started;
}


static void
join_thread(Thread& thread)
{
	if (thread.started)
		pthread_join(thread.thread, NULL);
	free(thread.stack);
	thread.stack = NULL;
}


// #pragma mark - initial values, isolation, a dlopen() after the start


static int32 sSlot;
static pthread_barrier_t sBarrier;

enum {
	MODULE_MAIN = 0,
	MODULE_NEEDED,
	MODULE_EARLY,
	MODULE_LATE,
	MODULE_COUNT
};

struct StartState {
	int			index;
	ThreadKind	kind;
	void*		slotValue;
	char		initialError[160];
	char		lateError[160];
	char		isolationError[160];
	unsigned*	values[MODULE_COUNT];
	unsigned char* zeroes[MODULE_COUNT];
};


static Module*
start_module(int index)
{
	switch (index) {
		case MODULE_MAIN:	return &sMain;
		case MODULE_NEEDED:	return &sNeeded;
		case MODULE_EARLY:	return &sEarly;
		default:			return &sLate;
	}
}


static unsigned
own_value(int thread, int module)
{
	return 0x10000000u + (thread << 8) + module;
}


static void
write_own(StartState& state, int module)
{
	Module& m = *start_module(module);
	state.values[module] = m.value();
	state.zeroes[module] = m.zeroes();
	*m.value() = own_value(state.index, module);
	memset(m.zeroes(), state.index + 1, m.size());
}


static void*
start_thread_function(void* data)
{
	StartState& state = *(StartState*)data;
	state.slotValue = tls_get(sSlot);

	char buffer[160];
	const char* error = NULL;
	for (int i = MODULE_MAIN; i <= MODULE_EARLY && error == NULL; i++)
		error = check_initial(*start_module(i), buffer, sizeof(buffer));
	if (error != NULL)
		strlcpy(state.initialError, error, sizeof(state.initialError));
	for (int i = MODULE_MAIN; i <= MODULE_EARLY; i++)
		write_own(state, i);

	pthread_barrier_wait(&sBarrier);
		// the main thread loads the late library now
	pthread_barrier_wait(&sBarrier);

	error = check_initial(sLate, buffer, sizeof(buffer));
	if (error != NULL)
		strlcpy(state.lateError, error, sizeof(state.lateError));
	write_own(state, MODULE_LATE);

	pthread_barrier_wait(&sBarrier);
		// everyone has written

	for (int i = 0; i < MODULE_COUNT; i++) {
		Module& m = *start_module(i);
		unsigned want = own_value(state.index, i);
		unsigned char fill = state.index + 1;
		bool zeroesKept = true;
		for (unsigned j = 0; j < m.size(); j++)
			zeroesKept &= m.zeroes()[j] == fill;
		if (*m.value() != want || m.value() != state.values[i]
			|| !zeroesKept) {
			snprintf(state.isolationError, sizeof(state.isolationError),
				"%s: value 0x%x at %p (want 0x%x at %p), .tbss %s", m.name,
				*m.value(), m.value(), want, state.values[i],
				zeroesKept ? "kept" : "changed");
			break;
		}
	}
	return NULL;
}


static void
check_start()
{
	sSlot = tls_allocate();
	tls_set(sSlot, (void*)(addr_t)0x1234);

	char buffer[160];
	const char* error = check_initial(sMain, buffer, sizeof(buffer));
	if (error == NULL)
		error = check_initial(sNeeded, buffer, sizeof(buffer));
	if (error == NULL)
		error = check_initial(sEarly, buffer, sizeof(buffer));
	report("main_thread", error == NULL, "%s",
		error != NULL ? error : "program, DT_NEEDED and dlopen()ed library "
			"TLS initialised in the main thread");
	*sMain.value() = 0xabcd;

	const int count = KIND_COUNT * kThreadsPerKind;
	StartState states[count];
	Thread threads[count];
	memset(states, 0, sizeof(states));
	pthread_barrier_init(&sBarrier, NULL, count + 1);

	int started = 0;
	for (int i = 0; i < count; i++) {
		states[i].index = i;
		states[i].kind = (ThreadKind)(i % KIND_COUNT);
		if (start_thread(threads[i], states[i].kind, start_thread_function,
				&states[i])) {
			started++;
		}
	}
	if (started != count) {
		report("start", false, "%d of %d threads started", started, count);
		// the barrier would never open
		exit(1);
	}

	pthread_barrier_wait(&sBarrier);
	bool lateLoaded = load(sLate);
	pthread_barrier_wait(&sBarrier);
	pthread_barrier_wait(&sBarrier);
	for (int i = 0; i < count; i++)
		join_thread(threads[i]);
	pthread_barrier_destroy(&sBarrier);

	for (int kind = 0; kind < KIND_COUNT; kind++) {
		int slotFailures = 0, initialFailures = 0, lateFailures = 0,
			isolationFailures = 0;
		const char* firstInitial = "";
		const char* firstLate = "";
		const char* firstIsolation = "";
		void* firstSlot = NULL;
		for (int i = 0; i < count; i++) {
			StartState& state = states[i];
			if (state.kind != kind)
				continue;
			if (state.slotValue != NULL && slotFailures++ == 0)
				firstSlot = state.slotValue;
			if (state.initialError[0] != '\0' && initialFailures++ == 0)
				firstInitial = state.initialError;
			if (state.lateError[0] != '\0' && lateFailures++ == 0)
				firstLate = state.lateError;
			if (state.isolationError[0] != '\0' && isolationFailures++ == 0)
				firstIsolation = state.isolationError;
			// distinct blocks: no address shared with another thread
			for (int j = 0; j < count; j++) {
				if (j == i)
					continue;
				for (int m = 0; m < MODULE_COUNT; m++) {
					if (states[j].values[m] == state.values[m]
						&& isolationFailures++ == 0) {
						firstIsolation = "two threads share a TLS block";
					}
				}
			}
		}

		char name[64];
		report(kind == KIND_OWN_STACK ? "slots_cleared_own_stack"
				: "slots_cleared_kernel_stack", slotFailures == 0,
			"%s: tls_get() of a tls_allocate()d slot not NULL in %d of %d "
			"new threads (first %p; the main thread's value is 0x1234)",
			kKindNames[kind], slotFailures, kThreadsPerKind, firstSlot);
		snprintf(name, sizeof(name), "initial_values_%s",
			kind == KIND_OWN_STACK ? "own_stack" : "kernel_stack");
		report(name, initialFailures == 0, "%s: %d of %d threads saw other "
			"than the program's, DT_NEEDED and early dlopen() library's "
			"initial TLS%s%s", kKindNames[kind], initialFailures,
			kThreadsPerKind, initialFailures ? ": " : "", firstInitial);
		snprintf(name, sizeof(name), "dlopen_after_start_%s",
			kind == KIND_OWN_STACK ? "own_stack" : "kernel_stack");
		report(name, lateLoaded && lateFailures == 0, "%s: %d of %d threads "
			"saw other than a library's initial TLS loaded after they "
			"started%s%s", kKindNames[kind], lateFailures, kThreadsPerKind,
			lateFailures ? ": " : "", firstLate);
		snprintf(name, sizeof(name), "isolation_%s",
			kind == KIND_OWN_STACK ? "own_stack" : "kernel_stack");
		report(name, isolationFailures == 0, "%s: %d problems among %d "
			"threads writing 4 modules' TLS at once%s%s", kKindNames[kind],
			isolationFailures, kThreadsPerKind, isolationFailures ? ": " : "",
			firstIsolation);
	}

	report("main_thread_kept", *sMain.value() == 0xabcd
			&& tls_get(sSlot) == (void*)(addr_t)0x1234,
		"the main thread's TLS value 0x%x (want 0xabcd), slot %p (want "
		"0x1234) after the threads", *sMain.value(), tls_get(sSlot));
}


// #pragma mark - a slot reused after an unload


static sem_id sToThread;
static sem_id sToMain;

struct ReuseState {
	unsigned	goneValue;
	unsigned	reuseValue;
	char		error[160];
};


static void*
reuse_thread_function(void* data)
{
	ReuseState& state = *(ReuseState*)data;
	// Some TLS first, so the thread's vector is up to date before A's
	// block is made.
	(*sMain.value())++;
	state.goneValue = *sGone.value();
	release_sem(sToMain);

	acquire_sem(sToThread);
		// "gone" is unloaded
	(*sMain.value())++;
	release_sem(sToMain);

	acquire_sem(sToThread);
		// "reuse" is loaded into gone's slot
	char buffer[160];
	const char* error = check_initial(sReuse, buffer, sizeof(buffer));
	if (error != NULL)
		strlcpy(state.error, error, sizeof(state.error));
	state.reuseValue = *sReuse.value();
	return NULL;
}


static void
check_slot_reuse(ThreadKind kind)
{
	ReuseState state;
	memset(&state, 0, sizeof(state));
	if (!load(sGone))
		return;

	Thread thread;
	if (!start_thread(thread, kind, reuse_thread_function, &state)) {
		report("slot_reuse", false, "pthread_create failed");
		unload(sGone);
		return;
	}
	acquire_sem(sToMain);
	unload(sGone);
	release_sem(sToThread);
	acquire_sem(sToMain);
	bool loaded = load(sReuse);
	release_sem(sToThread);
	join_thread(thread);
	if (loaded)
		unload(sReuse);

	report(kind == KIND_OWN_STACK ? "slot_reuse_own_stack"
			: "slot_reuse_kernel_stack",
		loaded && state.goneValue == sGone.initial && state.error[0] == '\0',
		"%s: a thread read library A's TLS (0x%x), A was unloaded, the "
		"thread used TLS, B was loaded into A's slot: B's value 0x%x (want "
		"0x%x)%s%s", kKindNames[kind], state.goneValue, state.reuseValue,
		sReuse.initial, state.error[0] ? "; " : "", state.error);
}


// #pragma mark - a new thread after an unload


struct AfterUnloadState {
	unsigned	written;
	unsigned	read;
	char		error[160];
};


static void*
after_unload_thread_function(void* data)
{
	AfterUnloadState& state = *(AfterUnloadState*)data;
	// The thread's first TLS access: a write to a library loaded after an
	// unload. Then another module's TLS, then the first one's again.
	state.written = 0x600d0000u + (unsigned)find_thread(NULL);
	*sReuse.value() = state.written;
	(*sMain.value())++;
	(*sNeeded.value())++;
	state.read = *sReuse.value();
	if (*sMain.value() != kMainInitial + 1)
		strlcpy(state.error, "the program's TLS changed", sizeof(state.error));
	return NULL;
}


static void
check_after_unload(ThreadKind kind)
{
	AfterUnloadState state;
	memset(&state, 0, sizeof(state));
	// An unload and a load afterwards (slot_reuse already did some).
	if (!load(sGone))
		return;
	unload(sGone);
	if (!load(sReuse))
		return;

	Thread thread;
	bool started = start_thread(thread, kind, after_unload_thread_function,
		&state);
	join_thread(thread);
	unload(sReuse);

	report(kind == KIND_OWN_STACK ? "after_unload_own_stack"
			: "after_unload_kernel_stack",
		started && state.read == state.written && state.error[0] == '\0',
		"%s: a thread started after a dlclose() wrote 0x%x to a library "
		"loaded after it, used other TLS, read 0x%x%s%s", kKindNames[kind],
		state.written, state.read, state.error[0] ? "; " : "", state.error);
}


// #pragma mark - concurrent dlopen()


static volatile bool sStop;
static int32 sConcurrentChecks;
static int32 sConcurrentFailures;
static char sConcurrentError[160];


static void*
concurrent_child(void*)
{
	char buffer[160];
	const char* error = check_initial(sLate, buffer, sizeof(buffer));
	if (error == NULL)
		error = check_initial(sEarly, buffer, sizeof(buffer));
	if (error == NULL)
		error = check_initial(sNeeded, buffer, sizeof(buffer));
	atomic_add(&sConcurrentChecks, 1);
	if (error != NULL && atomic_add(&sConcurrentFailures, 1) == 0)
		strlcpy(sConcurrentError, error, sizeof(sConcurrentError));
	return NULL;
}


static void*
concurrent_spawner(void* data)
{
	ThreadKind kind = (ThreadKind)(addr_t)data;
	while (!sStop) {
		Thread child;
		if (start_thread(child, kind, concurrent_child, NULL))
			join_thread(child);
		else
			free(child.stack);
	}
	return NULL;
}


static void
check_concurrent_dlopen()
{
	if (sLate.handle == NULL)
		return;
	sStop = false;
	Thread spawners[KIND_COUNT * 2];
	for (int i = 0; i < KIND_COUNT * 2; i++) {
		start_thread(spawners[i], (ThreadKind)(i % KIND_COUNT),
			concurrent_spawner, (void*)(addr_t)(i % KIND_COUNT));
	}

	int cycles = 0;
	bigtime_t end = system_time() + 1500000;
	while (system_time() < end) {
		bool gone = load(sGone);
		bool reuse = load(sReuse);
		if (reuse)
			*sReuse.value() = 1;
		if (gone)
			unload(sGone);
		if (reuse)
			unload(sReuse);
		cycles++;
	}
	sStop = true;
	for (int i = 0; i < KIND_COUNT * 2; i++)
		join_thread(spawners[i]);

	report("concurrent_dlopen", sConcurrentFailures == 0
			&& sConcurrentChecks > 0,
		"%d new threads of both kinds read their TLS while %d dlopen()/"
		"dlclose() cycles of two TLS libraries ran: %d wrong%s%s",
		(int)sConcurrentChecks, cycles, (int)sConcurrentFailures,
		sConcurrentFailures ? "; first: " : "", sConcurrentError);
}


// #pragma mark - many modules: churn, signals, cost


/*!	fix/rld-tls-hardening. libthread_tls_churn.so is copied to
	kChurnModules file names, which load as as many distinct TLS modules:
	with the program's, the DT_NEEDED library's and the early one they make
	the templates' vector grow at least 8 -> 16 -> 32 while other threads
	are in get_tls_address()'s slow path. Each part runs in a child process
	of its own (a fresh vector of templates each time; a crash or a hang
	ends only the child), which writes one result line to a pipe.
*/
static const int kChurnModules = 28;
static const int kChurnRounds = 3;
static const bigtime_t kChurnRoundTime = 600000;
static const bigtime_t kSignalTime = 1000000;
static const unsigned kChurnInitial = 0x4348524e;

static char sChurnDirectory[64];
static char sChurnPaths[kChurnModules][128];

struct ChurnHandle {
	void*			handle;
	unsigned*		(*value)(void);
	unsigned char*	(*zeroes)(void);
	unsigned		(*size)(void);
};


static bool
churn_open(int index, ChurnHandle& module)
{
	module.handle = dlopen(sChurnPaths[index], RTLD_NOW | RTLD_LOCAL);
	if (module.handle == NULL)
		return false;
	module.value = (unsigned* (*)(void))dlsym(module.handle,
		"tls_churn_value_address");
	module.zeroes = (unsigned char* (*)(void))dlsym(module.handle,
		"tls_churn_zeroes_address");
	module.size = (unsigned (*)(void))dlsym(module.handle,
		"tls_churn_zeroes_size");
	if (module.value == NULL || module.zeroes == NULL || module.size == NULL) {
		dlclose(module.handle);
		module.handle = NULL;
		return false;
	}
	return true;
}


static void
churn_paths(const char* directory)
{
	strlcpy(sChurnDirectory, directory, sizeof(sChurnDirectory));
	for (int i = 0; i < kChurnModules; i++) {
		snprintf(sChurnPaths[i], sizeof(sChurnPaths[i]),
			"%s/libthread_tls_churn_%02d.so", directory, i);
	}
}


static bool
copy_file(const char* from, const char* to)
{
	int in = open(from, O_RDONLY);
	if (in < 0)
		return false;
	int out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0755);
	if (out < 0) {
		close(in);
		return false;
	}
	char buffer[16384];
	ssize_t length;
	bool ok = true;
	while ((length = read(in, buffer, sizeof(buffer))) > 0)
		ok &= write(out, buffer, length) == length;
	close(in);
	close(out);
	return ok && length == 0;
}


/*!	Copies libthread_tls_churn.so (found through the images of the team
	once loaded) into a new directory under /tmp.
*/
static bool
make_churn_copies()
{
	char directory[] = "/tmp/thread_tls_churn_XXXXXX";
	if (mkdtemp(directory) == NULL)
		return false;
	churn_paths(directory);

	void* handle = dlopen("libthread_tls_churn.so", RTLD_NOW | RTLD_LOCAL);
	if (handle == NULL)
		return false;
	char path[B_PATH_NAME_LENGTH] = "";
	image_info info;
	int32 cookie = 0;
	while (get_next_image_info(B_CURRENT_TEAM, &cookie, &info) == B_OK) {
		if (strstr(info.name, "libthread_tls_churn.so") != NULL) {
			strlcpy(path, info.name, sizeof(path));
			break;
		}
	}
	dlclose(handle);

	bool ok = path[0] != '\0';
	for (int i = 0; ok && i < kChurnModules; i++)
		ok = copy_file(path, sChurnPaths[i]);
	return ok;
}


static void
remove_churn_copies()
{
	for (int i = 0; i < kChurnModules; i++)
		unlink(sChurnPaths[i]);
	rmdir(sChurnDirectory);
}


static volatile bool sChurnStop;
static int32 sChurnChecks;
static int32 sChurnFailures;
static int32 sChurnCycles;
static int32 sChurnFresh;
static char sChurnError[160];


static void
churn_fail(const char* format, ...)
{
	if (atomic_add(&sChurnFailures, 1) != 0)
		return;
	va_list args;
	va_start(args, format);
	vsnprintf(sChurnError, sizeof(sChurnError), format, args);
	va_end(args);
}


static unsigned
churn_tag(int thread, int module, unsigned sequence)
{
	return 0x80000000u | (thread << 20) | (module << 12)
		| (sequence & 0xfff);
}


/*!	Checks the calling thread's block of \a module: its initial contents,
	or the value this thread last wrote to it (\a last, 0 if none) while
	the module stayed loaded. Anything else is another module's block.
*/
static void
churn_check(const ChurnHandle& module, int index, unsigned last,
	const char* who)
{
	atomic_add(&sChurnChecks, 1);
	unsigned value = *module.value();
	if (value == kChurnInitial) {
		unsigned char* zeroes = module.zeroes();
		for (unsigned i = 0; i < module.size(); i++) {
			if (zeroes[i] != 0) {
				churn_fail("%s: module %d .tbss byte %u is 0x%02x", who,
					index, i, zeroes[i]);
				return;
			}
		}
		return;
	}
	if (last == 0 || value != last) {
		churn_fail("%s: module %d value 0x%x (want 0x%x or 0x%x)", who, index,
			value, kChurnInitial, last);
	}
}


static void*
churn_loader(void* data)
{
	int index = (int)(addr_t)data;
	ChurnHandle modules[kChurnModules];
	unsigned last[kChurnModules];
	unsigned sequence = 0;
	memset(last, 0, sizeof(last));
	while (!sChurnStop) {
		// Opens all, in opposite orders in the two loaders, touching each;
		// then closes all.
		for (int i = 0; i < kChurnModules; i++) {
			int m = index == 0 ? i : kChurnModules - 1 - i;
			if (!churn_open(m, modules[m])) {
				churn_fail("loader: dlopen(%s) failed", sChurnPaths[m]);
				modules[m].handle = NULL;
				continue;
			}
			churn_check(modules[m], m, last[m], "loader");
			last[m] = churn_tag(index, m, ++sequence);
			*modules[m].value() = last[m];
		}
		for (int i = kChurnModules; i-- > 0;) {
			if (modules[i].handle == NULL)
				continue;
			if (*modules[i].value() != last[i])
				churn_fail("loader: module %d lost its value", i);
			dlclose(modules[i].handle);
		}
		atomic_add(&sChurnCycles, 1);
	}
	return NULL;
}


static void*
churn_toucher(void* data)
{
	int index = (int)(addr_t)data;
	unsigned last[kChurnModules];
	unsigned sequence = 0;
	unsigned random = 0x9e3779b9u * (index + 1);
	memset(last, 0, sizeof(last));
	while (!sChurnStop) {
		random = random * 1103515245u + 12345u;
		int a = (random >> 8) % kChurnModules;
		int b = (a + 1 + (random >> 20) % (kChurnModules - 1)) % kChurnModules;
		ChurnHandle first, second;
		if (!churn_open(a, first)) {
			churn_fail("toucher: dlopen(%s) failed", sChurnPaths[a]);
			continue;
		}
		churn_check(first, a, last[a], "toucher");
		last[a] = churn_tag(index, a, ++sequence);
		*first.value() = last[a];
		if (churn_open(b, second)) {
			churn_check(second, b, last[b], "toucher");
			last[b] = churn_tag(index, b, ++sequence);
			*second.value() = last[b];
			if (*first.value() != last[a] || *second.value() != last[b]) {
				churn_fail("toucher: modules %d and %d: 0x%x, 0x%x (want 0x%x,"
					" 0x%x)", a, b, *first.value(), *second.value(), last[a],
					last[b]);
			}
			dlclose(second.handle);
		} else
			churn_fail("toucher: dlopen(%s) failed", sChurnPaths[b]);
		dlclose(first.handle);
	}
	return NULL;
}


static void*
churn_fresh_thread(void* data)
{
	// A new thread's first access to a module: only the initial contents.
	int m = (int)(addr_t)data;
	ChurnHandle module;
	if (!churn_open(m, module)) {
		churn_fail("new thread: dlopen(%s) failed", sChurnPaths[m]);
		return NULL;
	}
	churn_check(module, m, 0, "new thread");
	*module.value() = 1;
	dlclose(module.handle);
	atomic_add(&sChurnFresh, 1);
	return NULL;
}


static void*
churn_spawner(void* data)
{
	ThreadKind kind = (ThreadKind)(addr_t)data;
	int m = kind;
	while (!sChurnStop) {
		Thread thread;
		m = (m + 5) % kChurnModules;
		if (start_thread(thread, kind, churn_fresh_thread, (void*)(addr_t)m))
			join_thread(thread);
		else
			free(thread.stack);
	}
	return NULL;
}


static int
churn_child(int fd)
{
	alarm(30);
	// two loaders, a toucher of each kind twice, a spawner of each kind
	const int count = 2 + 2 * KIND_COUNT + KIND_COUNT;
	Thread threads[count];
	sChurnStop = false;
	int n = 0;
	for (int i = 0; i < 2; i++, n++)
		start_thread(threads[n], KIND_KERNEL_STACK, churn_loader,
			(void*)(addr_t)i);
	for (int i = 0; i < 2 * KIND_COUNT; i++, n++)
		start_thread(threads[n], (ThreadKind)(i % KIND_COUNT), churn_toucher,
			(void*)(addr_t)(2 + i));
	for (int i = 0; i < KIND_COUNT; i++, n++)
		start_thread(threads[n], (ThreadKind)i, churn_spawner,
			(void*)(addr_t)i);
	snooze(kChurnRoundTime);
	sChurnStop = true;
	for (int i = 0; i < count; i++)
		join_thread(threads[i]);

	dprintf(fd, "%d %d %d %d %s\n", (int)sChurnChecks, (int)sChurnFailures,
		(int)sChurnCycles, (int)sChurnFresh,
		sChurnFailures ? sChurnError : "-");
	return 0;
}


// A signal handler that uses dynamic TLS, interrupting new threads in the
// middle of their first accesses (the slow path, which grows their vector
// up to kChurnModules + 4 entries and allocates the blocks).

static ChurnHandle sHeld[kChurnModules];
static __thread int sSignalIndex = -1;
static int32 sSignalsHandled;
static thread_id sSignalTarget = -1;
static int32 sWorkerStage;
static int32* volatile sWorkerUserThread;
	// the current worker's user_thread (private user_thread_defs.h: the
	// pthread pointer, flags, wait_status, then defer_signals)
static int sSignalFD = -1;
static thread_id sLastSignalled = -1;


static void
signal_tls_handler(int)
{
	atomic_add(&sSignalsHandled, 1);
	atomic_set(&sLastSignalled, find_thread(NULL));
	int index = sSignalIndex;
	for (int m = 0; m < kChurnModules; m++) {
		unsigned* address = sHeld[m].value();
		if (address == NULL || area_for(address) < 0) {
			// a failure, not a crash: get_tls_address() gave no block
			churn_fail("handler: module %d TLS address %p (thread index %d, "
				"%d signals so far)", m, address, index,
				(int)atomic_get(&sSignalsHandled));
			return;
		}
		unsigned value = *address;
		if (value != kChurnInitial && value != churn_tag(index & 0xff, m, 0))
			churn_fail("handler: module %d value 0x%x", m, value);
	}
}


static void*
signal_worker(void* data)
{
	int index = (int)(addr_t)data;
	sWorkerUserThread = (int32*)tls_get(4);
		// TLS_USER_THREAD_SLOT
	sSignalIndex = index;
	for (int m = 0; m < kChurnModules; m++) {
		unsigned* address = sHeld[m].value();
		if (address == NULL || area_for(address) < 0) {
			void** vector = (void**)tls_get(5);
				// TLS_DYNAMIC_THREAD_VECTOR
			churn_fail("thread %d: module %d TLS address %p; vector %p, "
				"[0] %p, signalled %d", index, m, address, vector,
				vector != NULL ? vector[0] : NULL,
				atomic_get(&sLastSignalled) == find_thread(NULL));
			return NULL;
		}
		churn_check(sHeld[m], m, 0, "signalled thread");
		*sHeld[m].value() = churn_tag(index & 0xff, m, 0);
		atomic_set(&sWorkerStage, m + 1);
	}
	for (int m = 0; m < kChurnModules; m++) {
		if (*sHeld[m].value() != churn_tag(index & 0xff, m, 0))
			churn_fail("signalled thread: module %d lost its value", m);
	}
	atomic_add(&sChurnFresh, 1);
	return NULL;
}


static void*
signal_sender(void*)
{
	// The signals come in at any point of the thread's work, at the
	// scheduler's preemptions.
	while (!sChurnStop) {
		thread_id target = atomic_get(&sSignalTarget);
		if (target >= 0)
			send_signal(target, SIGUSR1);
		snooze(100);
	}
	return NULL;
}


/*!	SIGALRM in the signal child: a hang. Reports where the current thread
	was instead of only dying.
*/
static void
signal_alarm_handler(int)
{
	thread_id target = atomic_get(&sSignalTarget);
	thread_info info;
	memset(&info, 0, sizeof(info));
	if (target >= 0)
		get_thread_info(target, &info);
	int32* userThread = sWorkerUserThread;
	int defer = -1;
	unsigned long long pending = 0;
	if (userThread != NULL) {
		defer = userThread[4];
		pending = *(uint64*)(userThread + 6);
	}
	snooze(200000);
	int32 stageLater = sWorkerStage;
	thread_info infoLater;
	memset(&infoLater, 0, sizeof(infoLater));
	if (target >= 0)
		get_thread_info(target, &infoLater);
	dprintf(sSignalFD, "%d 1 %d %d hang: thread %d at stage %d (state %d, "
		"sem %d, user time %lld, kernel time %lld; 200 ms later stage %d, "
		"user %lld, kernel %lld), defer_signals %d, pending 0x%llx, %d "
		"signals handled, alarm in thread %d\n", (int)sChurnChecks,
		(int)sSignalsHandled, (int)sChurnFresh, (int)target,
		(int)sWorkerStage, (int)info.state, (int)info.sem,
		(long long)info.user_time, (long long)info.kernel_time,
		(int)stageLater, (long long)infoLater.user_time,
		(long long)infoLater.kernel_time, defer, pending,
		(int)sSignalsHandled, (int)find_thread(NULL));
	_exit(3);
}


static int
signal_child(int fd, bool withSignals)
{
	sSignalFD = fd;
	struct sigaction alarmAction = {};
	alarmAction.sa_handler = signal_alarm_handler;
	sigaction(SIGALRM, &alarmAction, NULL);
	alarm(20);
	for (int m = 0; m < kChurnModules; m++) {
		if (!churn_open(m, sHeld[m])) {
			dprintf(fd, "0 1 0 0 dlopen(%s) failed\n", sChurnPaths[m]);
			return 1;
		}
	}
	struct sigaction action = {};
	action.sa_handler = signal_tls_handler;
	action.sa_flags = SA_RESTART;
	sigaction(SIGUSR1, &action, NULL);

	if (!withSignals) {
		// The threads alone: a fresh team, 28 modules loaded by the main
		// thread, new threads make their first accesses.
		for (int i = 0; i < 20; i++) {
			pthread_t thread;
			if (pthread_create(&thread, NULL, signal_worker,
					(void*)(addr_t)(1000 + i)) == 0) {
				pthread_join(thread, NULL);
			}
		}
		dprintf(fd, "%d %d 0 %d %s\n", (int)sChurnChecks,
			(int)sChurnFailures, (int)sChurnFresh,
			sChurnFailures ? sChurnError : "-");
		return 0;
	}

	sChurnStop = false;
	Thread sender;
	start_thread(sender, KIND_KERNEL_STACK, signal_sender, NULL);
	bigtime_t end = system_time() + kSignalTime;
	for (int i = 0; system_time() < end; i++) {
		pthread_attr_t attributes;
		pthread_attr_init(&attributes);
		pthread_t thread;
		if (pthread_create(&thread, &attributes, signal_worker,
				(void*)(addr_t)i) == 0) {
			atomic_set(&sWorkerStage, 0);
			atomic_set(&sSignalTarget, get_pthread_thread_id(thread));
			pthread_join(thread, NULL);
			atomic_set(&sSignalTarget, -1);
		}
		pthread_attr_destroy(&attributes);
	}
	sChurnStop = true;
	join_thread(sender);

	dprintf(fd, "%d %d %d %d %s\n", (int)sChurnChecks, (int)sChurnFailures,
		(int)sSignalsHandled, (int)sChurnFresh,
		sChurnFailures ? sChurnError : "-");
	return 0;
}


struct ChildResult {
	bool	exited;
	int		status;
	int		checks;
	int		failures;
	int		count;
	int		threads;
	char	error[160];
};


static void
run_child(const char* self, const char* mode, ChildResult& result)
{
	memset(&result, 0, sizeof(result));
	strlcpy(result.error, "no result line", sizeof(result.error));
	int pipeFDs[2];
	if (pipe(pipeFDs) != 0)
		return;
	pid_t pid = fork();
	if (pid == 0) {
		close(pipeFDs[0]);
		char fd[16];
		snprintf(fd, sizeof(fd), "%d", pipeFDs[1]);
		execl(self, self, mode, sChurnDirectory, fd, (char*)NULL);
		_exit(127);
	}
	close(pipeFDs[1]);
	char line[256] = "";
	ssize_t length = 0, total = 0;
	while (total < (ssize_t)sizeof(line) - 1 && (length = read(pipeFDs[0],
			line + total, sizeof(line) - 1 - total)) > 0) {
		total += length;
	}
	line[total] = '\0';
	close(pipeFDs[0]);
	int status = 0;
	waitpid(pid, &status, 0);
	result.exited = WIFEXITED(status) && WEXITSTATUS(status) == 0;
	result.status = WIFEXITED(status) ? WEXITSTATUS(status)
		: -WTERMSIG(status);
	int offset = 0;
	if (sscanf(line, "%d %d %d %d %n", &result.checks, &result.failures,
			&result.count, &result.threads, &offset) == 4 && offset > 0) {
		strlcpy(result.error, line + offset, sizeof(result.error));
		char* newline = strchr(result.error, '\n');
		if (newline != NULL)
			*newline = '\0';
	}
}


static void
check_concurrent_churn(const char* self)
{
	int checks = 0, failures = 0, cycles = 0, fresh = 0, crashed = 0;
	char error[200] = "";
	for (int round = 0; round < kChurnRounds; round++) {
		ChildResult result;
		run_child(self, "--churn", result);
		checks += result.checks;
		failures += result.failures;
		cycles += result.count;
		fresh += result.threads;
		if (!result.exited) {
			crashed++;
			if (error[0] == '\0') {
				snprintf(error, sizeof(error), "round %d: child status %d",
					round, result.status);
			}
		} else if (result.failures > 0 && error[0] == '\0')
			snprintf(error, sizeof(error), "round %d: %s", round, result.error);
	}
	report("concurrent_churn", failures == 0 && crashed == 0 && checks > 0
			&& cycles > 0,
		"%d rounds of %d ms in new processes: %d TLS modules loaded and "
		"unloaded by 2 threads (%d cycles; templates 8 -> 16 -> 32 in each "
		"round) while 4 threads dlopen() them and use their TLS and %d new "
		"threads make first accesses: %d checks, %d wrong, %d children "
		"crashed%s%s", kChurnRounds, (int)(kChurnRoundTime / 1000),
		kChurnModules, cycles, fresh, checks, failures, crashed,
		error[0] ? "; first: " : "", error);
}


static void
check_fresh_many_modules(const char* self)
{
	ChildResult result;
	run_child(self, "--fresh", result);
	report("fresh_many_modules", result.exited && result.failures == 0
			&& result.threads == 20,
		"a new team dlopen()s %d TLS modules, then 20 new threads make their "
		"first accesses to them (each thread's vector grows to %d entries): "
		"%d threads done, %d checks, %d wrong, child status %d%s%s",
		kChurnModules, kChurnModules + 4, result.threads, result.checks,
		result.failures, result.status, result.failures ? "; first: " : "",
		result.failures ? result.error : "");
}


static void
check_signal_slow_path(const char* self)
{
	ChildResult result;
	run_child(self, "--signal", result);
	report("signal_slow_path", result.exited && result.failures == 0
			&& result.count > 0 && result.threads > 0,
		"a SIGUSR1 handler using the TLS of %d modules, sent every 100 us to "
		"new threads making their first accesses to them: %d threads, %d "
		"signals handled, %d checks, %d wrong, child status %d%s%s",
		kChurnModules, result.threads, result.count, result.checks,
		result.failures, result.status, result.failures ? "; first: " : "",
		result.failures ? result.error : "");
}


static bigtime_t sSlowPathTime;


static void*
measure_thread(void*)
{
	bigtime_t start = system_time();
	for (int m = 0; m < kChurnModules; m++)
		(*sHeld[m].value())++;
	sSlowPathTime = system_time() - start;
	return NULL;
}


/*!	CE-INFO only: what a TLS access costs on the fast path, and on the slow
	path (a new thread's first access to a module: vector growth and the
	block's allocation), for comparing runtime_loaders.
*/
static void
measure_paths()
{
	for (int m = 0; m < kChurnModules; m++) {
		if (!churn_open(m, sHeld[m])) {
			while (m-- > 0)
				dlclose(sHeld[m].handle);
			return;
		}
	}
	const int kAccesses = 1000000;
	unsigned* (*value)(void) = sHeld[0].value;
	bigtime_t start = system_time();
	for (int i = 0; i < kAccesses; i++)
		(*value())++;
	bigtime_t fast = system_time() - start;

	const int kThreads = 50;
	bigtime_t slow = 0;
	for (int i = 0; i < kThreads; i++) {
		pthread_t thread;
		if (pthread_create(&thread, NULL, measure_thread, NULL) != 0)
			break;
		pthread_join(thread, NULL);
		slow += sSlowPathTime;
	}
	for (int m = 0; m < kChurnModules; m++)
		dlclose(sHeld[m].handle);

	printf("CE-INFO %s: TLS access %lld ns on the fast path, %lld ns on the "
		"slow path (first access of a new thread, %d modules x %d threads)\n",
		SUITE, (long long)(fast * 1000 / kAccesses),
		(long long)(slow * 1000 / (kThreads * kChurnModules)), kChurnModules,
		kThreads);
	fflush(stdout);
}


int
main(int argc, char** argv)
{
	if (argc == 4 && (strcmp(argv[1], "--churn") == 0
			|| strcmp(argv[1], "--signal") == 0
			|| strcmp(argv[1], "--fresh") == 0)) {
		churn_paths(argv[2]);
		int fd = atoi(argv[3]);
		if (strcmp(argv[1], "--churn") == 0)
			return churn_child(fd);
		return signal_child(fd, strcmp(argv[1], "--signal") == 0);
	}

	sToThread = create_sem(0, "thread_tls to thread");
	sToMain = create_sem(0, "thread_tls to main");

	if (!load(sEarly))
		return 1;

	check_start();
	for (int kind = 0; kind < KIND_COUNT; kind++)
		check_slot_reuse((ThreadKind)kind);
	for (int kind = 0; kind < KIND_COUNT; kind++)
		check_after_unload((ThreadKind)kind);
	check_concurrent_dlopen();

	if (make_churn_copies()) {
		check_concurrent_churn(argv[0]);
		check_fresh_many_modules(argv[0]);
		check_signal_slow_path(argv[0]);
		measure_paths();
	} else
		report("churn_copies", false, "libthread_tls_churn.so not copied");
	remove_churn_copies();

	delete_sem(sToThread);
	delete_sem(sToMain);
	unload(sLate);
	unload(sEarly);

	printf("CE-INFO %s: %d failure(s)\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

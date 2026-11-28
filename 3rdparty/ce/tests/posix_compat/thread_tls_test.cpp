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
*/


#include <dlfcn.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <OS.h>
#include <TLS.h>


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


int
main()
{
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

	delete_sem(sToThread);
	delete_sem(sToMain);
	unload(sLate);
	unload(sEarly);

	printf("CE-INFO %s: %d failure(s)\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

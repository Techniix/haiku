/*
 * Copyright 2014, Paweł Dziepak, pdziepak@quarnos.org.
 * Distributed under the terms of the MIT License.
 */

#include "elf_tls.h"

#include <malloc.h>
#include <stdlib.h>
#include <string.h>

#include <support/TLS.h>

#include <locks.h>
#include <syscalls.h>
#include <tls.h>
#include <user_thread_defs.h>

#include <util/kernel_cpp.h>


class TLSBlock {
public:
	inline				TLSBlock();
	inline				TLSBlock(void* pointer);

	inline	status_t	Initialize(unsigned dso);

			void		Destroy();

			bool		IsInvalid() const	{ return fPointer == NULL; }

			void*		operator+(addr_t offset) const
							{ return (void*)((addr_t)fPointer + TLS_DTV_OFFSET + offset); }

private:
			void*		fPointer;
};

// A thread's vectors that were replaced by a larger one. They are freed when
// the thread exits, not when they are replaced: a signal handler that grows
// the vector may interrupt the fast path of get_tls_address() after its load
// of the vector pointer, which then reads the old vector (an entry copied to
// the new one, so still right). free()d, its first words held the heap's
// bookkeeping (thread_tls.signal_slow_path read "block" 0x60). With the
// vector doubling, they take at most as much memory as the current one.
struct RetiredVector {
	void*			vector;
	RetiredVector*	next;
};

class Generation {
public:
	inline				Generation();

			unsigned	Counter() const	{ return fCounter; }
			unsigned	Size() const	{ return fSize; }
			RetiredVector* Retired() const	{ return fRetired; }

			void		SetCounter(unsigned counter)	{ fCounter = counter; }
			void		SetSize(unsigned size)	{ fSize = size; }
			void		SetRetired(RetiredVector* retired)
							{ fRetired = retired; }

private:
			unsigned	fCounter;
			unsigned	fSize;
			RetiredVector* fRetired;
};

class DynamicThreadVector {
public:
	inline				DynamicThreadVector();

			void		DestroyAll();

	inline	TLSBlock	operator[](unsigned dso);

private:
			TLSBlock	_SlowPath(unsigned dso);

			bool		_DoesExist() const	{ return *fVector != NULL; }
			unsigned	_Size() const
							{ return _DoesExist()
									? fGeneration->Size() : 0; }

			unsigned	_Generation() const;

			status_t	_ResizeVector(unsigned minimumSize,
							unsigned generation);

			TLSBlock**	fVector;
			Generation*	fGeneration;
};


TLSBlockTemplates*	TLSBlockTemplates::fInstance;

// Guards the block templates. load_library() and unload_library() change
// them (under the runtime_loader's lock), while get_tls_address() reads them
// from any thread without that lock: a thread's first access to a module's
// TLS copies the module's template, and fTemplates may be reallocated by a
// dlopen() in another thread meanwhile. The fast path of get_tls_address()
// (the thread's block exists and its vector is up to date) takes no lock.
// Lock order: the runtime_loader lock, then this one, then the heap lock.
//
// Signals are deferred while the lock is held (TLSLocker). Otherwise a
// signal handler that uses a __thread variable through get_tls_address()
// gets the recursive lock on its own thread and runs the slow path on a
// half-updated vector, on fTemplates in the middle of a push_back(), or
// re-enters the runtime_loader heap from inside a malloc() of the
// interrupted slow path. defer_signals() costs two increments of the
// user_thread's counter and no syscall (one is_computer_on() when a signal
// came in meanwhile), and only the slow path pays it, which a thread runs
// once per module and generation. Signals are deferred before the lock is
// taken and allowed again after it is released: a handler that came in
// inside recursive_lock_lock() or _unlock() (the mutex held, the holder not
// yet or no longer set) waited for ever for the mutex its own thread held
// (thread_tls.signal_slow_path hung). A thread that waits for the lock with
// a signal pending retries the wait until the lock is free, as libroot's
// fork() does with its own lock.
//
// The fast path defers nothing: a handler that interrupts it and grows the
// vector leaves the old vector intact (RetiredVector). Remaining limit, the
// same as upstream Haiku's: a handler that interrupts dlopen() or dlclose()
// on its own thread and makes a first access to a module re-enters the
// runtime_loader heap (dlopen() and dlclose() are not async-signal-safe).
static const char* const kTLSLockName = "runtime_loader TLS";
static recursive_lock sTLSLock = RECURSIVE_LOCK_INITIALIZER(kTLSLockName);


// libroot's defer_signals() and undefer_signals() (user_thread.h); the
// runtime_loader has no is_computer_on(), so the syscall is called directly.
static inline void
defer_signals()
{
	((user_thread*)tls_get(TLS_USER_THREAD_SLOT))->defer_signals++;
}


static inline void
undefer_signals()
{
	user_thread* thread = (user_thread*)tls_get(TLS_USER_THREAD_SLOT);
	if (--thread->defer_signals == 0 && thread->pending_signals != 0) {
		// a dummy syscall: the pending signals are handled on its return
		_kern_is_computer_on();
	}
}


class TLSLocker {
public:
	TLSLocker()
	{
		defer_signals();
		recursive_lock_lock(&sTLSLock);
	}

	~TLSLocker()
	{
		recursive_lock_unlock(&sTLSLock);
		undefer_signals();
			// a signal that came in meanwhile is handled here, with the
			// lock free and the vector consistent
	}
};


void
TLSBlockTemplate::SetBaseAddress(addr_t baseAddress)
{
	fAddress = (void*)((addr_t)fAddress + baseAddress);
}


TLSBlock
TLSBlockTemplate::CreateBlock()
{
	void* pointer = memalign(fMemoryAlignment, fMemorySize + TLS_DTV_OFFSET);
	if (pointer == NULL)
		return TLSBlock();
	memset(pointer, 0, TLS_DTV_OFFSET);
	memcpy((char*)pointer + TLS_DTV_OFFSET, fAddress, fFileSize);
	if (fMemorySize > fFileSize)
		memset((char*)pointer + TLS_DTV_OFFSET + fFileSize, 0, fMemorySize - fFileSize);
	return TLSBlock(pointer);
}


TLSBlockTemplates&
TLSBlockTemplates::Get()
{
	if (fInstance == NULL)
		fInstance = new TLSBlockTemplates;
	return *fInstance;
}


unsigned
TLSBlockTemplates::Register(const TLSBlockTemplate& block)
{
	TLSLocker _;
	unsigned dso;

	if (!fFreeDSOs.empty()) {
		dso = fFreeDSOs.back();
		fFreeDSOs.pop_back();
		fTemplates[dso] = block;
	} else {
		dso = fTemplates.size();
		fTemplates.push_back(block);
	}

	fTemplates[dso].SetGeneration(fGeneration);
	return dso;
}


void
TLSBlockTemplates::Unregister(unsigned dso)
{
	if (dso == unsigned(-1))
		return;

	TLSLocker _;

	// Stamp the freed slot with the new generation: every thread whose
	// vector is older then drops its block for this slot on its next access.
	// Without it the slot kept the generation of its registration, so a
	// thread that made any TLS access between this unload and the slot's
	// reuse by the next module (its vector caught up with the generation)
	// went on using the unloaded module's block for the new module: another
	// module's data and size (Mesa's llvmpipe crashed in LLVM 21's
	// timeTraceProfilerBegin() on a non-null TimeTraceProfilerInstance).
	unsigned generation = fGeneration + 1;
	fTemplates[dso].SetGeneration(generation);
	fFreeDSOs.push_back(dso);
	__atomic_store_n(&fGeneration, generation, __ATOMIC_RELEASE);
}


void
TLSBlockTemplates::SetBaseAddress(unsigned dso, addr_t baseAddress)
{
	if (dso == unsigned(-1))
		return;

	TLSLocker _;
	fTemplates[dso].SetBaseAddress(baseAddress);
}


unsigned
TLSBlockTemplates::GetGeneration(unsigned dso) const
{
	if (dso == unsigned(-1))
		return fGeneration;
	return fTemplates[dso].Generation();
}


unsigned
TLSBlockTemplates::CurrentGeneration() const
{
	return __atomic_load_n(&fGeneration, __ATOMIC_ACQUIRE);
}


TLSBlock
TLSBlockTemplates::CreateBlock(unsigned dso)
{
	return fTemplates[dso].CreateBlock();
}


TLSBlockTemplates::TLSBlockTemplates()
	:
	fGeneration(0)
{
}


TLSBlock::TLSBlock()
	:
	fPointer(NULL)
{
}


TLSBlock::TLSBlock(void* pointer)
	:
	fPointer(pointer)
{
}


status_t
TLSBlock::Initialize(unsigned dso)
{
	fPointer = TLSBlockTemplates::Get().CreateBlock(dso).fPointer;
	return fPointer != NULL ? B_OK : B_NO_MEMORY;
}


void
TLSBlock::Destroy()
{
	free(fPointer);
	fPointer = NULL;
}


Generation::Generation()
	:
	fCounter(0),
	fSize(0),
	fRetired(NULL)
{
}


DynamicThreadVector::DynamicThreadVector()
	:
	fVector((TLSBlock**)tls_address(TLS_DYNAMIC_THREAD_VECTOR)),
	fGeneration(NULL)
{
	if (*fVector != NULL)
		fGeneration = (Generation*)*(void**)*fVector;
}


void
DynamicThreadVector::DestroyAll()
{
	// A signal handler's TLS access must not see the half-destroyed vector.
	defer_signals();

	fGeneration = _DoesExist() ? (Generation*)*(void**)*fVector : NULL;
	for (unsigned i = 0; i < _Size(); i++) {
		TLSBlock& block = (*fVector)[i + 1];
		if (!block.IsInvalid())
			block.Destroy();
	}

	free(*fVector);
	*fVector = NULL;

	if (fGeneration != NULL) {
		RetiredVector* retired = fGeneration->Retired();
		while (retired != NULL) {
			RetiredVector* next = retired->next;
			free(retired->vector);
			free(retired);
			retired = next;
		}
	}
	delete fGeneration;
	fGeneration = NULL;

	undefer_signals();
}


TLSBlock
DynamicThreadVector::operator[](unsigned dso)
{
	unsigned generation = TLSBlockTemplates::Get().CurrentGeneration();

	// Fast path, without the lock: the vector is up to date and has a block.
	// A signal handler may grow the vector at any point here. The size is
	// read before the vector pointer, so the vector read is at least that
	// large (an old one is kept, see RetiredVector), and the block is
	// returned by value.
	if (fGeneration != NULL && fGeneration->Counter() == generation) {
		unsigned size = fGeneration->Size();
		__asm__ __volatile__("" ::: "memory");
		TLSBlock* vector = *(TLSBlock* volatile*)fVector;
		if (vector != NULL && dso < size) {
			TLSBlock block = vector[dso + 1];
			if (!block.IsInvalid())
				return block;
		}
	}

	return _SlowPath(dso);
}


TLSBlock
DynamicThreadVector::_SlowPath(unsigned dso)
{
	TLSBlockTemplates& templates = TLSBlockTemplates::Get();
	TLSLocker _;
	unsigned generation = templates.GetGeneration(-1);

	// A signal handler may have made the vector between the constructor and
	// here (before signals were deferred): take its Generation, not the
	// NULL the constructor saw.
	fGeneration = _DoesExist() ? (Generation*)*(void**)*fVector : NULL;

	if (_DoesExist() && _Generation() < generation) {
		// Destroy the blocks of the slots that were unloaded (and maybe
		// reused by another module) since this vector was last brought up
		// to date. Slots past the templates' count have no blocks.
		unsigned count = std::min(_Size(), templates.Count());
		for (unsigned dsoIndex = 0; dsoIndex < count; dsoIndex++) {
			TLSBlock& block = (*fVector)[dsoIndex + 1];
			if (!block.IsInvalid()
				&& templates.GetGeneration(dsoIndex) > _Generation()) {
				block.Destroy();
			}
		}

		fGeneration->SetCounter(generation);
	}

	if (_Size() <= dso) {
		status_t result = _ResizeVector(dso + 1, generation);
		if (result != B_OK)
			return TLSBlock();
	}

	TLSBlock& block = (*fVector)[dso + 1];
	if (block.IsInvalid()) {
		status_t result = block.Initialize(dso);
		if (result != B_OK)
			return TLSBlock();
	}

	return block;
}


unsigned
DynamicThreadVector::_Generation() const
{
	if (fGeneration != NULL)
		return fGeneration->Counter();
	return unsigned(-1);
}


status_t
DynamicThreadVector::_ResizeVector(unsigned minimumSize, unsigned generation)
{
	static const unsigned kInitialSize = 4;
	unsigned oldSize = _Size();
	unsigned size = std::max(minimumSize, std::max(oldSize * 2, kInitialSize));
	if (minimumSize <= oldSize)
		return B_OK;

	// Everything that can fail comes before the vector changes, so a failure
	// leaves the thread's state as it was. The Generation of a new vector
	// used to be allocated after the (then) realloc(): when that failed, entry 0
	// (the Generation pointer; the memset() starts at entry 1) held garbage
	// while *fVector was set, so _DoesExist() was true and _Size() read
	// through the garbage pointer on the next access.
	Generation* newGeneration = NULL;
	if (fGeneration == NULL) {
		newGeneration = new Generation;
		if (newGeneration == NULL)
			return B_NO_MEMORY;

		// A new vector has no blocks, so it is up to date. It used to
		// start at 0: after any unload (generation > 0) the thread's next
		// access destroyed every block of a module loaded after that unload,
		// the ones it had just made included (their values were reset and
		// pointers to them dangled).
		newGeneration->SetCounter(generation);
	}

	// A new vector instead of realloc(): the old one is kept until the
	// thread exits (RetiredVector).
	RetiredVector* retired = NULL;
	if (*fVector != NULL) {
		retired = (RetiredVector*)malloc(sizeof(RetiredVector));
		if (retired == NULL) {
			delete newGeneration;
			return B_NO_MEMORY;
		}
	}
	TLSBlock* newVector = (TLSBlock*)malloc((size + 1) * sizeof(TLSBlock));
	if (newVector == NULL) {
		free(retired);
		delete newGeneration;
		return B_NO_MEMORY;
	}

	if (*fVector != NULL)
		memcpy((void*)newVector, *fVector, (oldSize + 1) * sizeof(TLSBlock));
	memset((void*)(newVector + oldSize + 1), 0,
		(size - oldSize) * sizeof(TLSBlock));
	if (newGeneration != NULL)
		fGeneration = newGeneration;
	*(Generation**)newVector = fGeneration;

	if (retired != NULL) {
		retired->vector = *fVector;
		retired->next = fGeneration->Retired();
		fGeneration->SetRetired(retired);
	}
	fGeneration->SetSize(size);
	*fVector = newVector;

	return B_OK;
}


void*
get_tls_address(unsigned dso, addr_t offset)
{
	DynamicThreadVector dynamicThreadVector;
	TLSBlock block = dynamicThreadVector[dso];
	if (block.IsInvalid())
		return NULL;
	return block + offset;
}


void
destroy_thread_tls()
{
	DynamicThreadVector().DestroyAll();
}


status_t
tls_reinit_after_fork()
{
	recursive_lock_init(&sTLSLock, kTLSLockName);
	return B_OK;
}


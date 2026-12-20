/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _USB_AUDIO_TEST_SHIM_AUTO_LOCK_H
#define _USB_AUDIO_TEST_SHIM_AUTO_LOCK_H

//!	The kernel's MutexLocker for usb_audio_uac2_test (see kernel.h here).

#include <lock.h>

class MutexLocker {
public:
	MutexLocker(mutex& lock) : fLock(&lock), fLocked(true)
		{ mutex_lock(fLock); }
	MutexLocker(mutex* lock, bool alreadyLocked = false, bool lockIfNotLocked
			= true)
		:
		fLock(lock),
		fLocked(alreadyLocked)
	{
		if (!fLocked && lockIfNotLocked) {
			mutex_lock(fLock);
			fLocked = true;
		}
	}
	~MutexLocker() { Unlock(); }
	bool Lock()
	{
		if (!fLocked) {
			mutex_lock(fLock);
			fLocked = true;
		}
		return true;
	}
	void Unlock()
	{
		if (fLocked)
			mutex_unlock(fLock);
		fLocked = false;
	}

private:
	mutex*	fLock;
	bool	fLocked;
};

#endif	// _USB_AUDIO_TEST_SHIM_AUTO_LOCK_H

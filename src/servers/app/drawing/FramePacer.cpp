/*
 * Copyright 2026, Renga contributors.
 * Copyright 2026, Ian Dumych, idumych@gmail.com.
 * Distributed under the terms of the MIT License.
 *
 * The pacing is adapted from RenkuOS's Compositor
 * (src/servers/app/Compositor.cpp, 4e80389657), see FramePacer.h.
 */


#include "FramePacer.h"

#include <Autolock.h>

#include "HWInterface.h"


// Used until the mode is known, and for modes without usable timing
static const bigtime_t kDefaultFrameInterval = 16667;


FramePacer::FramePacer(HWInterface* interface)
	:
	fInterface(interface),
	fDamageLock("frame pacer damage"),
	fWakePending(false),
	fWakeSem(create_sem(0, "frame pacer wake")),
	fThread(-1),
	fQuit(false),
	fRetrace(-1),
	fRetraceChecked(false),
	fUsesRetrace(false),
	fFrameInterval(kDefaultFrameInterval),
	fNextFrame(0),
	fFrames(0)
{
	if (fWakeSem < 0)
		return;

	// RetraceSemaphore() takes the interface's lock: the pacer is made
	// without it held (HWInterface::SetTearFree())
	fRetrace = fInterface->RetraceSemaphore();
	fRetraceChecked = true;
	fUsesRetrace = fRetrace >= 0;

	fThread = spawn_thread(&_ThreadEntry, "frame pacer",
		B_URGENT_DISPLAY_PRIORITY, this);
	if (fThread >= 0)
		resume_thread(fThread);
}


/*!	Must be called without the HWInterface locked: the thread may be
	waiting for it.
*/
FramePacer::~FramePacer()
{
	fQuit = true;
	delete_sem(fWakeSem);
	if (fThread >= 0) {
		status_t result;
		wait_for_thread(fThread, &result);
	}
}


status_t
FramePacer::InitCheck() const
{
	if (fWakeSem < 0)
		return fWakeSem;
	return fThread >= 0 ? B_OK : fThread;
}


void
FramePacer::AddDamage(const BRect& frame)
{
	if (!frame.IsValid())
		return;

	BAutolock _(fDamageLock);
	fDamage.Include(frame);
	if (!fWakePending) {
		fWakePending = true;
		release_sem_etc(fWakeSem, 1, B_DO_NOT_RESCHEDULE);
	}
}


bool
FramePacer::TakeDamage(BRegion& damage)
{
	BAutolock _(fDamageLock);
	fWakePending = false;
	if (fDamage.CountRects() == 0)
		return false;

	damage = fDamage;
	fDamage.MakeEmpty();
	return true;
}


void
FramePacer::SetMode(const display_mode& mode)
{
	uint64 pixels = (uint64)mode.timing.h_total * mode.timing.v_total;
	bigtime_t interval = kDefaultFrameInterval;
	if (pixels > 0 && mode.timing.pixel_clock > 0) {
		// pixel_clock is in kHz
		interval = (bigtime_t)(pixels * 1000 / mode.timing.pixel_clock);
		// 24 to 240 Hz; anything else is not a real refresh rate
		if (interval < 4166 || interval > 41667)
			interval = kDefaultFrameInterval;
	}
	fFrameInterval = interval;
}


uint32
FramePacer::Pacing() const
{
	return fUsesRetrace ? B_TEAR_FREE_RETRACE : B_TEAR_FREE_TIMER;
}


/*static*/ status_t
FramePacer::_ThreadEntry(void* data)
{
	((FramePacer*)data)->_Run();
	return B_OK;
}


void
FramePacer::_Run()
{
	while (!fQuit) {
		status_t status = acquire_sem(fWakeSem);
		if (status == B_INTERRUPTED)
			continue;
		if (status != B_OK)
			break;

		_WaitForFrame();
		if (fQuit)
			break;

		if (fInterface->LockParallelAccess()) {
			if (fInterface->PresentPendingFrame())
				atomic_add(&fFrames, 1);
			fInterface->UnlockParallelAccess();
		}
	}
}


/*!	Where the driver knows the vertical retrace, the copy is made right
	after it, running ahead of the scanout, so nothing tears. Otherwise
	this only limits the rate, and what comes after an idle moment goes
	straight to the screen.
*/
void
FramePacer::_WaitForFrame()
{
	if (!fRetraceChecked) {
		// takes the HWInterface's lock, so not from AddDamage()
		fRetrace = fInterface->RetraceSemaphore();
		fRetraceChecked = true;
	}

	if (fRetrace >= 0) {
		// Some drivers report the retrace at their own rate (virtio_gpu
		// after each transfer to the host, every 20 ms), so this waits
		// longer than a frame of the mode before it gives up and copies.
		bigtime_t timeout = fFrameInterval * 2;
		if (timeout < 50000)
			timeout = 50000;
		status_t status = acquire_sem_etc(fRetrace, 1, B_RELATIVE_TIMEOUT,
			timeout);
		if (status == B_OK || status == B_TIMED_OUT
			|| status == B_INTERRUPTED) {
			fUsesRetrace = true;
			return;
		}
		// the semaphore is gone: pace with the timer from now on
		fRetrace = -1;
		fUsesRetrace = false;
	}

	bigtime_t now = system_time();
	if (now < fNextFrame) {
		snooze_until(fNextFrame, B_SYSTEM_TIMEBASE);
		now = fNextFrame;
	}
	fNextFrame = now + fFrameInterval;
}

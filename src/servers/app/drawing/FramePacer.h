/*
 * Copyright 2026, Renga contributors.
 * Copyright 2026, Ian Dumych, idumych@gmail.com.
 * Distributed under the terms of the MIT License.
 *
 * The pacing (a thread woken by damage, the retrace or a timer, at most one
 * copy per frame) is adapted from RenkuOS's Compositor
 * (src/servers/app/Compositor.cpp, 4e80389657 "app_server: composite on a
 * thread, paced to the screen"), without the window buffers.
 */
#ifndef FRAME_PACER_H
#define FRAME_PACER_H


#include <Accelerant.h>
#include <Locker.h>
#include <OS.h>
#include <Region.h>


class HWInterface;


/*!	Renga (M-30, Kasen phase 1): tear-free drawing on the back buffer
	app_server already has. HWInterface::Invalidate() only notes the damage
	here; a thread copies what was noted to the screen at most once per
	frame: right after the vertical retrace where the driver reports it,
	otherwise paced by a timer at the mode's refresh rate. What follows an
	idle moment goes to the screen at once (timer) or at the next retrace.
	The thread sleeps while nothing changes.
*/
class FramePacer {
public:
								FramePacer(HWInterface* interface);
								~FramePacer();

			status_t			InitCheck() const;

			//! Notes damage. Called with the HWInterface locked; doesn't
			//! wait for anything.
			void				AddDamage(const BRect& frame);

			//! Takes what is pending (and empties it). Called with the
			//! HWInterface locked.
			bool				TakeDamage(BRegion& damage);

			//! The mode's refresh rate, for the timer.
			void				SetMode(const display_mode& mode);

			uint32				Pacing() const;
			uint32				Frames() const { return fFrames; }
			void				ResetFrames() { atomic_set(&fFrames, 0); }

private:
	static	status_t			_ThreadEntry(void* data);
			void				_Run();
			void				_WaitForFrame();

			HWInterface*		fInterface;
			BLocker				fDamageLock;
			BRegion				fDamage;
			bool				fWakePending;
			sem_id				fWakeSem;
			thread_id			fThread;
	volatile bool				fQuit;

			sem_id				fRetrace;
			bool				fRetraceChecked;
			bool				fUsesRetrace;
			bigtime_t			fFrameInterval;
			bigtime_t			fNextFrame;
			int32				fFrames;
};


#endif	// FRAME_PACER_H

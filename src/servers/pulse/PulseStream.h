/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef PULSE_STREAM_H
#define PULSE_STREAM_H


#include <atomic>

#include <MediaDefs.h>
#include <OS.h>

#include "protocol/format.h"
#include "protocol/playback.h"
#include "protocol/props.h"
#include "protocol/volume.h"


class BSoundPlayer;
class PulseServer;


/*!	One playback stream of a Pulse client: a ring buffer that the protocol
	thread fills with the client's audio (in the client's format) and the
	sound player's callback drains into the Media Kit (as float), one
	BSoundPlayer (a producer the system mixer sees as its own input) per
	stream.

	Threads: the protocol thread (PulseServer's event loop) owns everything
	but the read side; the callback only moves the read index, reads the
	volume and the flags below, and sets the "pending" flags the event loop
	turns into REQUEST, STARTED, UNDERFLOW and the reply to DRAIN. The
	callback never blocks: no locks, no allocation; it wakes the event loop
	through a non-blocking pipe write (PulseServer::Wake()).
*/
class PulseStream {
public:
								PulseStream(PulseServer* server,
									uint32 channel, uint32 index,
									const struct sample_spec& spec,
									const struct channel_map& map);
								~PulseStream();

			// the Media Kit side: a sound player named \a playerName
			// (the mixer's identity hook reads it, see PORTING.md)
			status_t			Start(const char* playerName,
									bigtime_t* _latency);

			uint32				Channel() const { return fChannel; }
			uint32				Index() const { return fIndex; }
			const sample_spec&	Spec() const { return fBuffer.ss; }
			const channel_map&	Map() const { return fMap; }
			struct playback_buffer& Buffer() { return fBuffer; }
			struct props&		Props() { return fProps; }

			// protocol thread
			// returns the bytes that did not fit (dropped: overflow)
			size_t				Write(const void* data, size_t size,
									uint32 seekMode, int64 offset);
			int64				WriteIndex() const
									{ return fWriteIndex.load(); }
			int64				ReadIndex() const;
			int64				Queued() const
									{ return WriteIndex() - ReadIndex(); }
			void				Flush();
			void				SetCorked(bool corked);
			bool				IsCorked() const { return fCorked; }
			void				SetDraining(uint32 tag);
			uint32				DrainTag() const { return fDrainTag; }
			void				ClearDrain() { fDrainTag = 0xffffffff; }
			void				SetVolume(const struct volume& volume);
			const struct volume& Volume() const { return fVolume; }
			void				SetMuted(bool muted);
			void				BufferAttrChanged();
				// after fBuffer.attr changed (SET_BUFFER_ATTR)
			bool				IsMuted() const { return fMuted; }
			bool				IsPlaying() const;
			uint64				PlayingFor() const { return fPlayingFor; }
			uint64				UnderrunFor() const { return fUnderrunFor; }
			bigtime_t			Latency() const { return fLatency; }

			// the events the callback left (each returned once)
			bool				TakeStarted();
			bool				TakeUnderflow(int64* readIndex);
			bool				TakeDrained();

private:
	static	void				_PlayBuffer(void* cookie, void* buffer,
									size_t size,
									const media_raw_audio_format& format);
			void				_Play(float* out, size_t frames);
			void				_Convert(float* out, int64 from,
									size_t frames);
			void				_Copy(uint8* to, int64 from, size_t size);

			PulseServer*		fServer;
			uint32				fChannel;
			uint32				fIndex;
			struct playback_buffer fBuffer;
			struct channel_map	fMap;
			struct props		fProps;
			uint32				fFrameSize;
			uint32				fSampleSize;

			uint8*				fRing;
			uint32				fRingSize;
				// MAXLENGTH rounded down to whole frames

			std::atomic<int64>	fWriteIndex;
				// written by the protocol thread only
			std::atomic<int64>	fReadIndex;
				// written by the callback only
			std::atomic<int64>	fFlushTo;
				// -1, or a write index the callback moves the read
				// index to (FLUSH)
			std::atomic<bool>	fCorked;
			std::atomic<bool>	fDraining;
			std::atomic<bool>	fUnderrun;
			std::atomic<bool>	fStartedPending;
			std::atomic<bool>	fUnderflowPending;
			std::atomic<bool>	fDrainedPending;
			std::atomic<int64>	fUnderflowAt;
			std::atomic<bool>	fMuted;
			struct volume		fVolume;
			float				fGain[CHANNELS_MAX];
				// what the callback multiplies by (volume, 0 when muted)
			std::atomic<uint64>	fPlayingFor;
			std::atomic<uint64>	fUnderrunFor;
			int64				fConsumedSinceWake;
				// callback only
			std::atomic<uint32>	fPrebuf;
			std::atomic<uint32>	fMinReq;
				// copies of the buffer attributes for the callback
			uint8*				fScratch;
			size_t				fScratchSize;
				// the callback's linear copy of the ring's bytes
			uint32				fDrainTag;

			BSoundPlayer*		fPlayer;
			bigtime_t			fLatency;
};


#endif	// PULSE_STREAM_H

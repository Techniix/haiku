/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "PulseStream.h"

#include <stdlib.h>
#include <string.h>

#include <new>

#include <SoundPlayer.h>

#include "PulseServer.h"
#include "protocol/defs.h"


// One Media Kit buffer: 20 ms (the mixer resamples and mixes per buffer;
// smaller ones cost more in QEMU and on slow machines, larger ones add
// latency, which Pulse clients are told about)
static const uint32 kBufferMilliseconds = 20;


PulseStream::PulseStream(PulseServer* server, uint32 channel, uint32 index,
	const struct sample_spec& spec, const struct channel_map& map)
	:
	fServer(server),
	fChannel(channel),
	fIndex(index),
	fMap(map),
	fRing(NULL),
	fRingSize(0),
	fWriteIndex(0),
	fReadIndex(0),
	fFlushTo(-1),
	fCorked(false),
	fDraining(false),
	fUnderrun(true),
	fStartedPending(false),
	fUnderflowPending(false),
	fDrainedPending(false),
	fUnderflowAt(0),
	fMuted(false),
	fPlayingFor(0),
	fUnderrunFor(0),
	fConsumedSinceWake(0),
	fPrebuf(0),
	fMinReq(0),
	fScratch(NULL),
	fScratchSize(0),
	fDrainTag(ID_INVALID),
	fPlayer(NULL),
	fLatency(0)
{
	memset(&fBuffer, 0, sizeof(fBuffer));
	fBuffer.ss = spec;
	fFrameSize = sample_spec_frame_size(&spec);
	fSampleSize = sample_spec_sample_size(&spec);
	fBuffer.frame_size = fFrameSize;
	props_init(&fProps);
	volume_make(&fVolume, spec.channels);
	for (uint32 i = 0; i < CHANNELS_MAX; i++)
		fGain[i] = 1.0f;
	if (fFrameSize > 0) {
		fRingSize = MAXLENGTH - MAXLENGTH % fFrameSize;
		fRing = (uint8*)malloc(fRingSize);
	}
}


PulseStream::~PulseStream()
{
	if (fPlayer != NULL) {
		fPlayer->SetHasData(false);
		fPlayer->Stop();
		delete fPlayer;
	}
	free(fRing);
	free(fScratch);
	props_clear(&fProps);
}


status_t
PulseStream::Start(const char* playerName, bigtime_t* _latency)
{
	if (fRing == NULL || fFrameSize == 0)
		return B_NO_MEMORY;

	uint32 frames = fBuffer.ss.rate * kBufferMilliseconds / 1000;
	if (frames < 64)
		frames = 64;
	// the callback's copy of one buffer in the client's format; a player
	// that asks for more is served in pieces of this size
	fScratchSize = (size_t)frames * fFrameSize;
	fScratch = (uint8*)malloc(fScratchSize);
	if (fScratch == NULL)
		return B_NO_MEMORY;

	media_raw_audio_format format;
	format.frame_rate = fBuffer.ss.rate;
	format.channel_count = fBuffer.ss.channels;
	format.format = media_raw_audio_format::B_AUDIO_FLOAT;
	format.byte_order = B_MEDIA_HOST_ENDIAN;
	format.buffer_size = (size_t)frames * sizeof(float)
		* fBuffer.ss.channels;

	fPlayer = new(std::nothrow) BSoundPlayer(&format, playerName,
		&_PlayBuffer, NULL, this);
	if (fPlayer == NULL)
		return B_NO_MEMORY;
	status_t status = fPlayer->InitCheck();
	if (status != B_OK) {
		delete fPlayer;
		fPlayer = NULL;
		return status;
	}
	status = fPlayer->Start();
	if (status != B_OK) {
		delete fPlayer;
		fPlayer = NULL;
		return status;
	}
	fPlayer->SetHasData(true);
	fLatency = fPlayer->Latency();
	if (_latency != NULL)
		*_latency = fLatency;
	return B_OK;
}


int64
PulseStream::ReadIndex() const
{
	int64 read = fReadIndex.load(std::memory_order_acquire);
	int64 flush = fFlushTo.load(std::memory_order_acquire);
	return flush > read ? flush : read;
}


size_t
PulseStream::Write(const void* data, size_t size, uint32 seekMode,
	int64 offset)
{
	int64 write = fWriteIndex.load(std::memory_order_relaxed);
	int64 read = ReadIndex();
	int64 target;
	switch (seekMode) {
		case SEEK_ABSOLUTE:
			target = offset;
			break;
		case SEEK_RELATIVE_ON_READ:
			target = read + offset;
			break;
		case SEEK_RELATIVE:
		case SEEK_RELATIVE_END:
		default:
			target = write + offset;
			break;
	}
	// never behind what was already played, never more than the ring
	// ahead of it
	if (target < read)
		target = read;
	if (target - read > (int64)fRingSize)
		target = read + fRingSize;
	if (target > write) {
		// a gap: silence (the client skipped forward)
		int64 gap = target - write;
		while (gap > 0) {
			uint32 position = (uint32)(write % fRingSize);
			uint32 chunk = fRingSize - position;
			if ((int64)chunk > gap)
				chunk = (uint32)gap;
			sample_spec_silence(&fBuffer.ss, fRing + position, chunk);
			write += chunk;
			gap -= chunk;
		}
	}
	write = target;
	if (seekMode == SEEK_RELATIVE)
		fBuffer.requested -= offset;

	int64 space = (int64)fRingSize - (write - read);
	size_t count = space > 0 ? (size_t)space : 0;
	if (count > size)
		count = size;
	const uint8* source = (const uint8*)data;
	size_t left = count;
	while (left > 0) {
		uint32 position = (uint32)(write % fRingSize);
		size_t chunk = fRingSize - position;
		if (chunk > left)
			chunk = left;
		memcpy(fRing + position, source, chunk);
		source += chunk;
		write += chunk;
		left -= chunk;
	}
	fWriteIndex.store(write, std::memory_order_release);
	fBuffer.requested -= size;
	return size - count;
}


void
PulseStream::Flush()
{
	fFlushTo.store(fWriteIndex.load(), std::memory_order_release);
	if (fBuffer.attr.prebuf > 0)
		fBuffer.in_prebuf = true;
	fPlayingFor = 0;
	fUnderrunFor = 0;
	fUnderrun = true;
}


void
PulseStream::SetCorked(bool corked)
{
	fCorked = corked;
	if (!corked) {
		fPlayingFor = 0;
		fUnderrunFor = 0;
	}
}


void
PulseStream::SetDraining(uint32 tag)
{
	fDrainTag = tag;
	fDraining = true;
}


bool
PulseStream::IsPlaying() const
{
	return !fCorked && !fUnderrun && fPlayer != NULL;
}


void
PulseStream::SetVolume(const struct volume& volume)
{
	fVolume = volume;
	SetMuted(fMuted);
}


void
PulseStream::SetMuted(bool muted)
{
	fMuted = muted;
	for (uint32 i = 0; i < CHANNELS_MAX; i++) {
		float gain = 1.0f;
		if (fVolume.channels == 1)
			gain = fVolume.values[0];
		else if (i < fVolume.channels)
			gain = fVolume.values[i];
		fGain[i] = muted ? 0.0f : gain;
	}
}


void
PulseStream::BufferAttrChanged()
{
	fPrebuf = fBuffer.attr.prebuf;
	fMinReq = fBuffer.attr.minreq;
}


bool
PulseStream::TakeStarted()
{
	return fStartedPending.exchange(false);
}


bool
PulseStream::TakeUnderflow(int64* readIndex)
{
	if (!fUnderflowPending.exchange(false))
		return false;
	*readIndex = fUnderflowAt;
	return true;
}


bool
PulseStream::TakeDrained()
{
	if (!fDrainedPending.exchange(false))
		return false;
	return true;
}


// #pragma mark - the sound player's thread


/*static*/ void
PulseStream::_PlayBuffer(void* cookie, void* buffer, size_t size,
	const media_raw_audio_format& format)
{
	PulseStream* stream = (PulseStream*)cookie;
	size_t frameBytes = sizeof(float) * format.channel_count;
	if (format.format != media_raw_audio_format::B_AUDIO_FLOAT
		|| format.channel_count != stream->fBuffer.ss.channels
		|| frameBytes == 0) {
		memset(buffer, 0, size);
		return;
	}
	float* out = (float*)buffer;
	size_t frames = size / frameBytes;
	size_t pieceFrames = stream->fScratchSize / stream->fFrameSize;
	while (frames > 0) {
		size_t piece = frames < pieceFrames ? frames : pieceFrames;
		stream->_Play(out, piece);
		out += piece * format.channel_count;
		frames -= piece;
	}
}


void
PulseStream::_Copy(uint8* to, int64 from, size_t size)
{
	while (size > 0) {
		uint32 position = (uint32)(from % fRingSize);
		size_t chunk = fRingSize - position;
		if (chunk > size)
			chunk = size;
		memcpy(to, fRing + position, chunk);
		to += chunk;
		from += chunk;
		size -= chunk;
	}
}


void
PulseStream::_Convert(float* out, int64 from, size_t frames)
{
	_Copy(fScratch, from, frames * fFrameSize);
	uint32 channels = fBuffer.ss.channels;
	const uint8* in = fScratch;
	for (size_t frame = 0; frame < frames; frame++) {
		for (uint32 channel = 0; channel < channels; channel++) {
			float value;
			switch (fBuffer.ss.format) {
				case SAMPLE_U8:
					value = ((int)in[0] - 128) / 128.0f;
					break;
				case SAMPLE_S16LE:
				{
					int16 sample;
					memcpy(&sample, in, 2);
					value = sample / 32768.0f;
					break;
				}
				case SAMPLE_S24LE:
				{
					int32 sample = (int32)((uint32)in[0] << 8
						| (uint32)in[1] << 16 | (uint32)in[2] << 24) >> 8;
					value = sample / 8388608.0f;
					break;
				}
				case SAMPLE_S24_32LE:
				{
					int32 sample;
					memcpy(&sample, in, 4);
					sample = (int32)((uint32)sample << 8) >> 8;
					value = sample / 8388608.0f;
					break;
				}
				case SAMPLE_S32LE:
				{
					int32 sample;
					memcpy(&sample, in, 4);
					value = sample / 2147483648.0f;
					break;
				}
				case SAMPLE_FLOAT32LE:
					memcpy(&value, in, 4);
					break;
				default:
					value = 0;
					break;
			}
			*out++ = value * fGain[channel];
			in += fSampleSize;
		}
	}
}


void
PulseStream::_Play(float* out, size_t frames)
{
	uint32 channels = fBuffer.ss.channels;
	size_t need = frames * fFrameSize;
	int64 read = fReadIndex.load(std::memory_order_relaxed);
	int64 flush = fFlushTo.exchange(-1);
	if (flush > read)
		read = flush;

	bool wake = false;
	if (fCorked) {
		memset(out, 0, frames * channels * sizeof(float));
		fReadIndex.store(read, std::memory_order_release);
		return;
	}

	int64 write = fWriteIndex.load(std::memory_order_acquire);
	int64 avail = write - read;
	size_t consumed = 0;
	if (avail >= (int64)need) {
		_Convert(out, read, frames);
		consumed = need;
		if (fUnderrun.exchange(false)) {
			fStartedPending = true;
			wake = true;
		}
		fPlayingFor += need;
	} else {
		size_t availFrames = avail > 0 ? (size_t)avail / fFrameSize : 0;
		bool draining = fDraining;
		size_t played = 0;
		if ((fPrebuf == 0 || draining) && availFrames > 0) {
			_Convert(out, read, availFrames);
			played = availFrames;
			consumed = availFrames * fFrameSize;
			fPlayingFor += consumed;
		}
		memset(out + played * channels, 0,
			(frames - played) * channels * sizeof(float));
		if (draining && avail - (int64)consumed < (int64)fFrameSize) {
			fDraining = false;
			fDrainedPending = true;
			wake = true;
		} else {
			fUnderrunFor += need - consumed;
			if (!fUnderrun.exchange(true)) {
				fUnderflowAt = read + consumed;
				fUnderflowPending = true;
				wake = true;
			}
		}
	}
	fReadIndex.store(read + consumed, std::memory_order_release);

	fConsumedSinceWake += consumed;
	uint32 minReq = fMinReq;
	if (fConsumedSinceWake >= (int64)(minReq > 0 ? minReq : need)) {
		fConsumedSinceWake = 0;
		wake = true;
	}
	if (wake)
		fServer->Wake();
}

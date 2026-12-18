/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	The mixer's linear interpolation resampler (Interpolate.cpp), built
	into this program from the mixer's sources, so it needs no Media Kit
	services and runs on every image.

	RenkuOS #797: the old kernel advanced a float position per output
	sample and counted on it reaching exactly srcSampleCount at the end of
	a call. Rounding often left it a source sample short, and the next call
	started a sample out of step, which is a click. The mixer calls the
	resampler once per piece of every buffer (split where its ring wraps),
	with arbitrary counts.

	The test pushes a ramp at 44.1 kHz through
	Interpolate in such pieces, to 96 kHz and to 48 kHz. Linear
	interpolation of a ramp is a ramp, so the step between two output
	samples must be the piece's ratio (source count / output count). Across
	a call boundary it must lie between the two pieces' ratios. A slip of a
	source sample makes that step about one sample too large or too small.

	The float kernel clamps to [-1, 1], so the ramp runs from 0 to 0.9
	(sample i is i * scale; the resampler's sample before the first is 0,
	position 0) and every output value is turned back into a source
	position, value / scale. Float resolution near 0.9 is then about 0.1
	source samples, well below the slips looked for.
*/


#include <MediaDefs.h>

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "Interpolate.h"


#define SUITE "mixer_interpolate"

static int sFailures = 0;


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


/*!	Resamples a ramp in \a calls pieces from \a sourceRate to \a destRate
	and counts the steps between output samples that are not the ratio of
	their piece (or between the ratios of two pieces, across a call).
*/
static void
check_rate(const char* name, double sourceRate, double destRate, int calls)
{
	Interpolate resampler(media_raw_audio_format::B_AUDIO_FLOAT,
		media_raw_audio_format::B_AUDIO_FLOAT);

	// piece sizes like the mixer's: a buffer split at an arbitrary point
	// where the ring wraps, so the counts vary from call to call
	srand(797);
	float source[2048];
	float dest[4096];
	double nextSample = 1;
	double accumulated = 0;
	int32 destDone = 0;
	float lastValue = 0;
	double lastRatio = 0;
	bool haveLast = false;
	int bad = 0;
	double worst = 0;
	int worstCall = -1;
	int64 consumed = 0;

	// the source runs to at most 600 samples a call
	const double scale = 0.9 / (600.0 * calls);

	for (int call = 0; call < calls; call++) {
		int32 sourceCount = 1 + rand() % 600;
		// the output count of a piece, rounded the way the mixer splits
		// its frames: the running total, so nothing is lost overall
		accumulated += sourceCount * destRate / sourceRate;
		int32 destCount = (int32)floor(accumulated) - destDone;
		if (destCount <= 0) {
			// too few source samples for an output sample: carried over
			accumulated -= sourceCount * destRate / sourceRate;
			continue;
		}
		destDone += destCount;
		for (int32 i = 0; i < sourceCount; i++)
			source[i] = (float)((nextSample + i) * scale);
		nextSample += sourceCount;
		consumed += sourceCount;

		resampler.Resample(source, sizeof(float), sourceCount, dest,
			sizeof(float), destCount, 1.0f);

		double ratio = double(sourceCount) / destCount;
		for (int32 k = 0; k < destCount; k++) {
			// the output as a source position
			float value = (float)(dest[k] / scale);
			if (haveLast) {
				double step = value - lastValue;
				double low = k == 0 ? fmin(ratio, lastRatio) : ratio;
				double high = k == 0 ? fmax(ratio, lastRatio) : ratio;
				// float resolution near 0.9, in source samples: about 0.1
				double slack = 0.25;
				double error = 0;
				if (step < low - slack)
					error = low - step;
				else if (step > high + slack)
					error = step - high;
				if (error > 0) {
					if (bad < 3) {
						printf("CE-INFO %s: call %d (%" B_PRId32 " to %" B_PRId32
							"), output %" B_PRId32 ": step %.3f, want %.3f to "
							"%.3f (position %.3f after %.3f)\n", name, call,
							sourceCount, destCount, k, step, low, high, value,
							lastValue);
					}
					bad++;
					if (error > worst) {
						worst = error;
						worstCall = call;
					}
				}
			}
			lastValue = value;
			haveLast = true;
		}
		lastRatio = ratio;
	}

	// the output trails the input by one source sample (the kernel
	// interpolates between the sample before and the current one), so the
	// last output is at most two samples behind the last input
	double behind = nextSample - 1 - lastValue;
	report(name, bad == 0 && behind >= 0 && behind <= 2.5,
		"%.1f to %.1f kHz, %d calls, %" B_PRId64 " source samples: %d steps "
		"off their piece's ratio (worst by %.3f samples, call %d); the last "
		"output %.2f samples behind the input (want 0 to 2.5)",
		sourceRate / 1000, destRate / 1000, calls, consumed, bad, worst,
		worstCall, behind);
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	check_rate("up_96k", 44100, 96000, 2000);
	check_rate("up_48k", 44100, 48000, 2000);
	check_rate("down_44k", 48000, 44100, 2000);
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _PULSE_STREAM_IDENTITY_H
#define _PULSE_STREAM_IDENTITY_H


/*!	Roadmap R10 part 1 (relay M-21): which Linux program a stream of
	pulse_server (src/servers/pulse) plays for. The server names each
	stream's sound player "pulse:<binary>/<name>"; the system mixer
	(AudioMixer::_IdentifyApplication()) reads that name only from
	producers whose team is the server (its signature, and its executable
	in the system's servers directory), and gives the stream
	the application signature RENGA_LINUX_APP_SIGNATURE_PREFIX "<binary>"
	and the name <name>, so that each Linux program is an application of
	its own in the per-application volume controls, its volume and mute
	remembered per signature. No other program can claim an identity this
	way: for any other team the name means nothing.

	<binary> is the program's file name in letters, digits and "._+-" (at
	most 24 characters); <name> its application.name (any text without
	control characters); the whole name fits B_MEDIA_NAME_LENGTH.
	Header-only; PORTING.md, "Per-application audio, routing and
	loopback".
*/


#include <string.h>

#include <String.h>


#define RENGA_PULSE_SERVER_SIGNATURE	"application/x-vnd.Renga-PulseServer"
#define RENGA_PULSE_STREAM_PREFIX		"pulse:"
#define RENGA_LINUX_APP_SIGNATURE_PREFIX	"application/x-vnd.Renga-linux-"


namespace BPrivate {


/*!	Splits a pulse_server stream name into the application's signature and
	name. False if \a streamName is not one (then nothing is set).
*/
static inline bool
parse_pulse_stream_name(const char* streamName, BString& signature,
	BString& name)
{
	size_t prefixLength = strlen(RENGA_PULSE_STREAM_PREFIX);
	if (streamName == NULL
		|| strncmp(streamName, RENGA_PULSE_STREAM_PREFIX, prefixLength) != 0)
		return false;
	const char* binary = streamName + prefixLength;
	const char* slash = strchr(binary, '/');
	if (slash == NULL || slash == binary || slash - binary > 24)
		return false;
	for (const char* c = binary; c < slash; c++) {
		if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z')
				|| (*c >= '0' && *c <= '9') || *c == '.' || *c == '_'
				|| *c == '+' || *c == '-'))
			return false;
	}
	signature = RENGA_LINUX_APP_SIGNATURE_PREFIX;
	signature.Append(binary, slash - binary);
	name = slash + 1;
	if (name.IsEmpty())
		name.SetTo(binary, slash - binary);
	return true;
}


}	// namespace BPrivate


#endif	// _PULSE_STREAM_IDENTITY_H

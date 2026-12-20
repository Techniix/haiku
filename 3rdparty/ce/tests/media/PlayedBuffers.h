/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef PLAYED_BUFFERS_H
#define PLAYED_BUFFERS_H


/*!	Shared by media_test and media_sound_test (relay A-26): what each card
	played, read from MultiAudioNode's hidden "renga:played_buffers"
	parameter, so that a test can tell where the sound went in the guest.
*/


#include <MediaAddOn.h>
#include <MediaRoster.h>
#include <ParameterWeb.h>
#include <String.h>

#include <stdio.h>
#include <string.h>


/*!	What a card's node played so far (MultiAudioNode's hidden
	"renga:played_buffers" parameter): its producers' buffers, and how
	many were audible on the left and on the right. The host records the
	second card unreliably (relay Q-24: its recording catches the first
	card's sound and misses its own), so routing is judged here, in the
	guest; the host's recordings of the second card are informational.
*/
struct Played {
	bool	ok;
	int64	buffers;
	int64	left;
	int64	right;
};


static inline Played
played_on(const BString& card)
{
	Played played = { false, 0, 0, 0 };
	BMediaRoster* roster = BMediaRoster::Roster();
	live_node_info infos[32];
	int32 count = 32;
	if (roster->GetLiveNodes(infos, &count, NULL, NULL, NULL,
			B_PHYSICAL_OUTPUT) != B_OK)
		return played;
	for (int32 i = 0; i < count && !played.ok; i++) {
		// the card by its live name or by its dormant node's name
		dormant_node_info dormant;
		if (card != infos[i].name
			&& (roster->GetDormantNodeFor(infos[i].node, &dormant) != B_OK
				|| card != dormant.name))
			continue;
		BParameterWeb* web;
		if (roster->GetParameterWebFor(infos[i].node, &web) != B_OK)
			continue;
		for (int32 j = 0; j < web->CountParameters(); j++) {
			BParameter* parameter = web->ParameterAt(j);
			if (strcmp(parameter->Kind(), "renga:played_buffers") != 0)
				continue;
			char text[128];
			size_t size = sizeof(text);
			bigtime_t when;
			if (parameter->GetValue(text, &size, &when) == B_OK) {
				text[min_c(size, sizeof(text) - 1)] = '\0';
				played.ok = sscanf(text, "buffers=%" B_SCNd64 " left=%"
					B_SCNd64 " right=%" B_SCNd64, &played.buffers,
					&played.left, &played.right) == 3;
			}
			break;
		}
		delete web;
	}
	return played;
}


static inline Played
played_since(const BString& card, const Played& before)
{
	Played now = played_on(card);
	now.ok = now.ok && before.ok;
	now.buffers -= before.buffers;
	now.left -= before.left;
	now.right -= before.right;
	return now;
}


/*!	Whether one side of a card was \a want (audible or silent) during a
	phase, from \a audible of \a buffers counted: audible in at least 60%
	of at least 10 buffers (a phase's tone plays throughout it), silent in
	at most 5% of them, or 3 buffers, whichever is more (a silent side may
	carry the tail of the phase before).
*/
static inline bool
side_is(int64 audible, int64 buffers, bool want)
{
	if (want)
		return buffers >= 10 && audible * 10 >= buffers * 6;
	return audible <= 3 || audible * 20 <= buffers;
}


//!	"<left>/<right> of <buffers>", for a check's detail.
static inline BString
played_text(const Played& played)
{
	BString text;
	if (!played.ok)
		return "unreadable";
	text.SetToFormat("%" B_PRId64 "/%" B_PRId64 " of %" B_PRId64,
		played.left, played.right, played.buffers);
	return text;
}


#endif	// PLAYED_BUFFERS_H

/*
 * Copyright 2005-2008, Jérôme Duval, jerome.duval@free.fr.
 * Distributed under the terms of the MIT License.
 */
#ifndef _WINDOW_PRIVATE_H
#define _WINDOW_PRIVATE_H


#include <Window.h>


/* Private window looks */

const window_look kDesktopWindowLook = window_look(4);
const window_look kLeftTitledWindowLook = window_look(25);

/* Private window feels */

const window_feel kDesktopWindowFeel = window_feel(1024);
const window_feel kMenuWindowFeel = window_feel(1025);
const window_feel kWindowScreenFeel = window_feel(1026);
const window_feel kPasswordWindowFeel = window_feel(1027);
const window_feel kOffscreenWindowFeel = window_feel(1028);

/* Private window types */

const window_type kWindowScreenWindow = window_type(1026);

/* Private window flags */

const uint32 kWindowScreenFlag = 0x10000;
const uint32 kAcceptKeyboardFocusFlag = 0x40000;
	// Accept keyboard input even if B_AVOID_FOCUS is set

/* RenkuOS (35189feb3b, M-22 item 2, Kasen phase 2): per-pixel transparency
   on a composited desktop. RenkuOS puts these in <Window.h> and
   <InterfaceDefs.h>; Renga keeps them private until an architect decision
   makes them public (relay Q-K2). The value is RenkuOS's, so applications
   built for it work. */
const uint32 B_TRANSPARENT_WINDOW = 0x80000000;

#ifdef __cplusplus
extern "C"
#endif
bool is_composited_desktop();

#endif // _WINDOW_PRIVATE_H

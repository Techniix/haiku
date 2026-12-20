/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */
#ifndef _KERNEL_DRIVER_CHOICE_INFO_H
#define _KERNEL_DRIVER_CHOICE_INFO_H


/*!	Driver choice (docs/design/driver-choice.md): the declaration a driver
	makes about itself, kept apart from driver_choice.h so that driver glue
	(FreeBSD compatibility, LinuxKPI) can include it alone.
*/


#include <SupportDefs.h>


/*!	A driver's own declaration. A legacy driver, or a new-style module's
	image, exports it as

		driver_choice_info driver_choice = { 1, "linuxkpi", "0.5", false };

	A driver without it is "native", has the system's version and is a
	default.
*/
typedef struct {
	uint32		version;			// DRIVER_CHOICE_INFO_VERSION
	const char*	kind;				// "native", "linuxkpi" or "ported"
	const char*	driver_version;
	bool		alternative;		// claims nothing unless chosen
} driver_choice_info;

#define DRIVER_CHOICE_INFO_VERSION	1
#define DRIVER_CHOICE_SYMBOL		"driver_choice"


#endif	// _KERNEL_DRIVER_CHOICE_INFO_H

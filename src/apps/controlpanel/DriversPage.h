/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */
#ifndef DRIVERS_PAGE_H
#define DRIVERS_PAGE_H


#include <GroupView.h>


/*!	Control Panel page "Devices and drivers" (roadmap F-26/F-28; driver
	choice, docs/design/driver-choice.md section 6): every PCI device with
	a status light, its active driver and why it runs, and "Change
	driver..." to choose among the drivers that can run it, disable the
	device or go back to the default. Everything goes through
	libdriverchoice, the driver policy's only writer.
*/
BView*	create_drivers_page(BView* heading, bool printColumns = false);
	// printColumns: "--fit" prints each titled column's width and its
	// title's width (batch 21, Control Panel audit piece 4b)

// Test hooks the Control Panel window forwards to the page (the harness
// drives the page with these, the same code the buttons use):
//   kMsgDriverRows: reply "row" strings, one per shown device:
//     "<location>\t<device>\t<driver>\t<why>\t<light>"
//   kMsgDriverAction ("location", "action": use|disable|reset|sheet,
//     "driver"): reply "status" (int32), "message"; "sheet" opens
//     "Change driver..." for the device
static const uint32 kMsgDriverRows = 'cpDl';
static const uint32 kMsgDriverAction = 'cpDa';

void	drivers_page_handle_test(BMessage* message);


#endif	// DRIVERS_PAGE_H

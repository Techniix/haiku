/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Renguin test (batch 17, roadmap R9): SDL2 in the Debian root finds a
 * gamepad through udev, as on a Linux desktop, not by probing /dev/input:
 * Debian's SDL2 with Debian's libudev1 (systemd's) on Renguin's /sys and
 * uevents. One line per check, then "ok".
 *
 *  udev            SDL chose udev for joystick discovery (its debug log
 *                  says "Using udev for joystick device discovery" and not
 *                  "udev init failed")
 *  hotplug_add     a uinput pad made after SDL_Init() arrives as
 *                  SDL_JOYDEVICEADDED (in udev mode only the udev monitor
 *                  reports new pads)
 *  buttons         SDL opens it: its name, at least 5 buttons and 2 axes
 *  press           BTN_SOUTH written to uinput arrives as button 0 down
 *  hotplug_remove  destroying the pad arrives as SDL_JOYDEVICEREMOVED
 */
#include <SDL2/SDL.h>

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>


#define CHECK(condition, ...) \
	do { \
		if (!(condition)) { \
			printf("FAIL %s:%d: ", __func__, __LINE__); \
			printf(__VA_ARGS__); \
			printf(" (errno %d %s; SDL: %s)\n", errno, strerror(errno), \
				SDL_GetError()); \
			printf("SDL log:\n%s", sLog); \
			exit(1); \
		} \
	} while (0)


static char sLog[8192];


static void
log_output(void* userData, int category, SDL_LogPriority priority,
	const char* message)
{
	size_t used = strlen(sLog);
	snprintf(sLog + used, sizeof(sLog) - used, "%s\n", message);
}


static void
emit(int fd, int type, int code, int value)
{
	struct input_event event;
	memset(&event, 0, sizeof(event));
	event.type = type;
	event.code = code;
	event.value = value;
	CHECK(write(fd, &event, sizeof(event)) == sizeof(event), "uinput write");
}


//! Waits up to \a seconds for an event of \a type; 1 if it came.
static int
wait_event(Uint32 type, int seconds, SDL_Event* _event)
{
	Uint32 end = SDL_GetTicks() + seconds * 1000;
	while (SDL_GetTicks() < end) {
		SDL_Event event;
		while (SDL_PollEvent(&event)) {
			if (event.type == type) {
				*_event = event;
				return 1;
			}
		}
		SDL_Delay(10);
	}
	return 0;
}


static int
make_pad(void)
{
	int pad = open("/dev/uinput", O_RDWR | O_CLOEXEC);
	CHECK(pad >= 0, "open /dev/uinput");
	CHECK(ioctl(pad, UI_SET_EVBIT, EV_KEY) == 0, "UI_SET_EVBIT EV_KEY");
	CHECK(ioctl(pad, UI_SET_EVBIT, EV_ABS) == 0, "UI_SET_EVBIT EV_ABS");
	int buttons[] = { BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_START };
	for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++)
		CHECK(ioctl(pad, UI_SET_KEYBIT, buttons[i]) == 0, "UI_SET_KEYBIT");
	int axes[] = { ABS_X, ABS_Y };
	for (size_t i = 0; i < 2; i++) {
		CHECK(ioctl(pad, UI_SET_ABSBIT, axes[i]) == 0, "UI_SET_ABSBIT");
		struct uinput_abs_setup setup;
		memset(&setup, 0, sizeof(setup));
		setup.code = axes[i];
		setup.absinfo.minimum = -32768;
		setup.absinfo.maximum = 32767;
		CHECK(ioctl(pad, UI_ABS_SETUP, &setup) == 0, "UI_ABS_SETUP");
	}
	struct uinput_setup setup;
	memset(&setup, 0, sizeof(setup));
	setup.id.bustype = BUS_USB;
	// not in SDL's controller list, so the name stays the pad's own
	setup.id.vendor = 0x1209;
	setup.id.product = 0x0001;
	setup.id.version = 0x0100;
	strcpy(setup.name, "Renguin SDL pad");
	CHECK(ioctl(pad, UI_DEV_SETUP, &setup) == 0, "UI_DEV_SETUP");
	CHECK(ioctl(pad, UI_DEV_CREATE) == 0, "UI_DEV_CREATE");
	return pad;
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	SDL_LogSetOutputFunction(&log_output, NULL);
	SDL_LogSetPriority(SDL_LOG_CATEGORY_INPUT, SDL_LOG_PRIORITY_DEBUG);
	// HIDAPI would look at /dev/hidraw* for known pads first; this pad is
	// an evdev one
	SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "0");
	CHECK(SDL_Init(SDL_INIT_JOYSTICK) == 0, "SDL_Init");
	CHECK(strstr(sLog, "Using udev for joystick device discovery") != NULL
		&& strstr(sLog, "udev init failed") == NULL, "SDL did not use udev");
	printf("udev\n");

	int before = SDL_NumJoysticks();
	int pad = make_pad();
	SDL_Event event;
	CHECK(wait_event(SDL_JOYDEVICEADDED, 5, &event), "no SDL_JOYDEVICEADDED"
		" (%d joysticks before, %d now)", before, SDL_NumJoysticks());
	printf("hotplug_add\n");

	SDL_Joystick* joystick = SDL_JoystickOpen(event.jdevice.which);
	CHECK(joystick != NULL, "SDL_JoystickOpen");
	const char* name = SDL_JoystickName(joystick);
	CHECK(name != NULL && strstr(name, "Renguin SDL pad") != NULL,
		"name \"%s\"", name);
	CHECK(SDL_JoystickNumButtons(joystick) >= 5
		&& SDL_JoystickNumAxes(joystick) >= 2, "%d buttons, %d axes",
		SDL_JoystickNumButtons(joystick), SDL_JoystickNumAxes(joystick));
	printf("buttons\n");

	// let SDL's first reads settle before the press
	SDL_Delay(100);
	while (SDL_PollEvent(&event))
		;
	emit(pad, EV_KEY, BTN_SOUTH, 1);
	emit(pad, EV_SYN, SYN_REPORT, 0);
	CHECK(wait_event(SDL_JOYBUTTONDOWN, 3, &event) && event.jbutton.button == 0,
		"no button 0 down");
	printf("press\n");

	SDL_JoystickID id = SDL_JoystickInstanceID(joystick);
	CHECK(ioctl(pad, UI_DEV_DESTROY) == 0, "UI_DEV_DESTROY");
	CHECK(wait_event(SDL_JOYDEVICEREMOVED, 5, &event)
		&& event.jdevice.which == id, "no SDL_JOYDEVICEREMOVED");
	printf("hotplug_remove\n");
	SDL_JoystickClose(joystick);
	close(pad);
	SDL_Quit();
	printf("ok\n");
	return 0;
}

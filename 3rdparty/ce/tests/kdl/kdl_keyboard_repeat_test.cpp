/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	RenkuOS #958: a USB keyboard refuses repeat values that make no sense.

	KB_SET_KEY_REPEAT_RATE took a negative rate, which made the repeat
	interval negative (10000000 / rate), and KB_SET_KEY_REPEAT_DELAY took
	any value, a negative delay included. Both now give B_BAD_VALUE and
	leave the setting as it was.

	Needs a USB keyboard: the harness attaches two (QEMU usb-kbd) when the
	run includes crashlog_test. The program puts the keyboard's own values
	back when it is done.
*/


#include <OS.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <keyboard_mouse_driver.h>


#define SUITE "kdl_keyboard_repeat"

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


static status_t
control(int fd, uint32 op, void* value, size_t size)
{
	return ioctl(fd, op, value, size) == 0 ? B_OK : errno;
}


int
main()
{
	printf("CE-SUITE " SUITE " START\n");
	fflush(stdout);

	// the keyboards appear a little after boot
	char path[PATH_MAX] = "";
	for (int i = 0; i < 50 && path[0] == '\0'; i++) {
		DIR* dir = opendir("/dev/input/keyboard/usb");
		if (dir != NULL) {
			while (dirent* entry = readdir(dir)) {
				if (entry->d_name[0] == '.')
					continue;
				snprintf(path, sizeof(path), "/dev/input/keyboard/usb/%s",
					entry->d_name);
				break;
			}
			closedir(dir);
		}
		if (path[0] == '\0')
			snooze(200000);
	}
	int fd = path[0] != '\0' ? open(path, O_RDWR) : -1;
	report("keyboard", fd >= 0, "%s: %s", path[0] != '\0' ? path : "none",
		fd >= 0 ? "open" : strerror(errno));
	if (fd < 0) {
		printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
		return 1;
	}

	int32 rate = 0;
	bigtime_t delay = 0;
	status_t gotRate = control(fd, KB_GET_KEY_REPEAT_RATE, &rate,
		sizeof(rate));
	status_t gotDelay = control(fd, KB_GET_KEY_REPEAT_DELAY, &delay,
		sizeof(delay));

	int32 badRate = -1;
	status_t setRate = control(fd, KB_SET_KEY_REPEAT_RATE, &badRate,
		sizeof(badRate));
	int32 rateAfter = 0;
	control(fd, KB_GET_KEY_REPEAT_RATE, &rateAfter, sizeof(rateAfter));
	report("negative_rate", gotRate == B_OK && setRate == B_BAD_VALUE
			&& rateAfter == rate,
		"rate -1: %s (want %s); rate %d before, %d after",
		strerror(setRate), strerror(B_BAD_VALUE), (int)rate, (int)rateAfter);

	bigtime_t badDelay = -250000;
	status_t setDelay = control(fd, KB_SET_KEY_REPEAT_DELAY, &badDelay,
		sizeof(badDelay));
	bigtime_t delayAfter = 0;
	control(fd, KB_GET_KEY_REPEAT_DELAY, &delayAfter, sizeof(delayAfter));
	report("negative_delay", gotDelay == B_OK && setDelay == B_BAD_VALUE
			&& delayAfter == delay,
		"delay -250 ms: %s (want %s); delay %lld us before, %lld after",
		strerror(setDelay), strerror(B_BAD_VALUE), (long long)delay,
		(long long)delayAfter);

	// a sensible value still works
	int32 goodRate = 250000;
	status_t setGood = control(fd, KB_SET_KEY_REPEAT_RATE, &goodRate,
		sizeof(goodRate));
	report("valid_rate", setGood == B_OK, "rate 250000: %s",
		strerror(setGood));

	// the keyboard's own values back
	if (gotRate == B_OK && rate > 0)
		control(fd, KB_SET_KEY_REPEAT_RATE, &rate, sizeof(rate));
	if (gotDelay == B_OK && delay >= 0)
		control(fd, KB_SET_KEY_REPEAT_DELAY, &delay, sizeof(delay));
	close(fd);

	printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
	fflush(stdout);
	return sFailures == 0 ? 0 : 1;
}

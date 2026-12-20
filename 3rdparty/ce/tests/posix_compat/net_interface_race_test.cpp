/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */

/*!	Regression test for a network stack race (renga-raw gate of the batch 19
	audio preview, 2026-12-16: "ASSERT FAILED interfaces.cpp:483 (flags &
	IFF_UP) == 0" in net_server). remove_interface() called SetDown(),
	which does nothing while the interface is busy or not up yet; when an
	_SetUp() on another thread was under way, it set IFF_UP after the
	removal, and the interface was destroyed while up.

	Here a tunnel interface (tun/N: no hardware, no reader needed) is added
	and removed in a loop while other threads keep bringing it up and down,
	so that a bring-up straddles the removal. On the old code the kernel
	stops in the debugger (the run fails); on the fixed code every cycle
	ends with the interface gone.

	  net_interface_race.cycles    the add/remove cycles ran, the up/down
	                               threads ran, no stray interface is left
	  net_interface_race.cleanup   the interface can be added, set up and
	                               removed afterwards
*/


#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#include <unistd.h>

#include <OS.h>


#define SUITE "net_interface_race"

static const char* kName = "tun/7";
static const int kUpThreads = 3;
static const bigtime_t kDuration = 20000000;	// 20 s

static int sFailures = 0;
static volatile bool sStop = false;
static int32 sUps = 0;
static int32 sDowns = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[1024];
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


static void
set_address(sockaddr* address, const char* dotted)
{
	sockaddr_in* in = (sockaddr_in*)address;
	memset(in, 0, sizeof(*in));
	in->sin_len = sizeof(*in);
	in->sin_family = AF_INET;
	inet_pton(AF_INET, dotted, &in->sin_addr);
}


static int
add_interface(int socket)
{
	ifaliasreq request;
	memset(&request, 0, sizeof(request));
	strlcpy(request.ifra_name, kName, sizeof(request.ifra_name));
	set_address((sockaddr*)&request.ifra_addr, "10.213.7.1");
	set_address((sockaddr*)&request.ifra_mask, "255.255.255.0");
	set_address((sockaddr*)&request.ifra_broadaddr, "10.213.7.255");
	return ioctl(socket, SIOCAIFADDR, &request, sizeof(request));
}


//! SIOCDIFADDR without an address: the whole interface goes.
static int
remove_interface(int socket)
{
	ifreq request;
	memset(&request, 0, sizeof(request));
	strlcpy(request.ifr_name, kName, sizeof(request.ifr_name));
	request.ifr_addr.sa_family = AF_UNSPEC;
	request.ifr_addr.sa_len = 0;
	return ioctl(socket, SIOCDIFADDR, &request, sizeof(request));
}


static int
set_up(int socket, bool up)
{
	ifreq request;
	memset(&request, 0, sizeof(request));
	strlcpy(request.ifr_name, kName, sizeof(request.ifr_name));
	if (ioctl(socket, SIOCGIFFLAGS, &request, sizeof(request)) != 0)
		return -1;
	if (up)
		request.ifr_flags |= IFF_UP;
	else
		request.ifr_flags &= ~IFF_UP;
	return ioctl(socket, SIOCSIFFLAGS, &request, sizeof(request));
}


static bool
exists(int socket)
{
	ifreq request;
	memset(&request, 0, sizeof(request));
	strlcpy(request.ifr_name, kName, sizeof(request.ifr_name));
	return ioctl(socket, SIOCGIFINDEX, &request, sizeof(request)) == 0;
}


/*!	Removes the interface, retrying for up to 1 s while it is busy. (A busy
	interface is not found by name for SIOCGIFINDEX either, so exists() is
	only meaningful once the up/down threads have stopped.)
*/
static bool
remove_retrying(int socket, int32* retries)
{
	bigtime_t until = system_time() + 1000000;
	while (remove_interface(socket) != 0) {
		if (system_time() >= until)
			return false;
		(*retries)++;
		snooze(200);
	}
	return true;
}


static void*
toggle(void*)
{
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	bool up = true;
	while (!sStop) {
		if (set_up(fd, up) == 0)
			atomic_add(up ? &sUps : &sDowns, 1);
		up = !up;
	}
	close(fd);
	return NULL;
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) {
		report("cycles", false, "socket: %s", strerror(errno));
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}
	if (exists(fd))
		remove_interface(fd);

	pthread_t threads[kUpThreads];
	for (int i = 0; i < kUpThreads; i++)
		pthread_create(&threads[i], NULL, toggle, NULL);

	// A busy interface (an up/down under way) is not found by its name, so
	// SIOCDIFADDR is refused now and then (upstream behaviour, not the bug):
	// retry it. Only a removal refused for a whole second counts as failed;
	// until then the interface is still there and every add would fail with
	// "Name in use" (the first version of this test stopped cycling there).
	int32 cycles = 0, addFailed = 0, removeRetries = 0, removeFailed = 0;
	int firstError = 0;
	bigtime_t end = system_time() + kDuration;
	while (system_time() < end) {
		if (add_interface(fd) != 0) {
			addFailed++;
			if (firstError == 0)
				firstError = errno;
			snooze(1000);
			continue;
		}
		// let a bring-up start, then remove under it
		snooze(cycles % 7 * 50);
		if (!remove_retrying(fd, &removeRetries))
			removeFailed++;
		cycles++;
	}
	sStop = true;
	for (int i = 0; i < kUpThreads; i++)
		pthread_join(threads[i], NULL);

	bool leftOver = exists(fd);
	if (leftOver)
		remove_retrying(fd, &removeRetries);
	report("cycles", cycles > 100 && sUps > 0 && removeFailed == 0
			&& !leftOver,
		"%" B_PRId32 " add/remove cycles in %d s, %" B_PRId32 " ups and %"
		B_PRId32 " downs from %d threads; %" B_PRId32 " adds failed (first "
		"error: %s), %" B_PRId32 " removes refused while busy and retried, %"
		B_PRId32 " refused for 1 s; %s left over", cycles,
		(int)(kDuration / 1000000), sUps, sDowns, kUpThreads, addFailed,
		firstError != 0 ? strerror(firstError) : "none", removeRetries,
		removeFailed, leftOver ? "an interface" : "nothing");

	// With the threads stopped nothing is busy, but the device of the last
	// interface may still be on its way out: give an add up to 1 s.
	int added = -1, addError = 0;
	for (int i = 0; i < 100 && added != 0; i++) {
		added = add_interface(fd);
		if (added != 0) {
			addError = errno;
			snooze(10000);
		}
	}
	int up = set_up(fd, true);
	int removed = remove_interface(fd);
	report("cleanup", added == 0 && up == 0 && removed == 0 && !exists(fd),
		"add %d (%s), up %d, remove %d, %s", added,
		added == 0 ? "ok" : strerror(addError), up, removed,
		exists(fd) ? "still there" : "gone");

	close(fd);
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */

/*!	Regression test for two races in the network stack's socket module
	(net_socket.cpp), on the receive path that a device's consumer thread
	runs.

	1. socket_aborted() and socket_connected() (found by this test,
	   2026-12-19): TCP checks has_parent() and calls set_aborted() later,
	   without the parent's lock; in between, accept() may already have
	   taken the child socket from its parent's list, and it was removed
	   a second time. On the old code, with --smp 2 or 4, the kernel
	   stops in the loopback's consumer thread: "ASSERT FAILED
	   (DoublyLinkedList.h:513)" or a page fault in socket_aborted().
	2. socket_acquire(), which the receive path calls to find the socket
	   of an incoming packet (TCP's EndpointManager, raw IPv4 and IPv6
	   sockets): it checked the reference count and took a reference
	   afterwards, so the count could go from 0 back to 1 while the
	   socket was being deleted. With upstream's check in
	   WeakPointer::GetUnchecked() that is the KDL "illegal usage of
	   GetUnchecked" seen on real hardware (relay M-41, mt7921e consumer
	   thread, speed test in Linux Chromium). Its window is a few
	   instructions wide; this test has not hit it in QEMU.

	Phase 1, 10 s: TCP connections over the loopback that send a segment
	and are reset at once (SO_LINGER 0) from both ends, while a thread
	accepts and resets the other ends. Phase 2, 10 s: raw ICMP sockets
	opened and closed while other threads ping the loopback, each with
	one echo in flight. The phases run one after the other: a ping flood
	fills the loopback's queue, and TCP's SYNs would be dropped.

	  net_socket_acquire.tcp_churn   the TCP threads made connections
	  net_socket_acquire.raw_churn   raw sockets opened and closed and
	                                 pings were sent meanwhile
*/


#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <netinet/in.h>
#include <netinet/ip_icmp.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <OS.h>


#define SUITE "net_socket_acquire"

static const int kTcpThreads = 4;
static const int kRawThreads = 2;
static const int kPingThreads = 2;
static const bigtime_t kDuration = 10000000;	// 10 s per phase

static int sFailures = 0;
static volatile bool sStop = false;
static int32 sConnections = 0;
static int32 sConnectFailures = 0;
static int32 sConnectTimeouts = 0;
static int32 sAccepted = 0;
static int32 sRawSockets = 0;
static int32 sRawFailures = 0;
static int32 sPings = 0;
static int sListener = -1;
static uint16 sPort = 0;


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
reset_close(int fd)
{
	struct linger linger = { 1, 0 };
	setsockopt(fd, SOL_SOCKET, SO_LINGER, &linger, sizeof(linger));
	close(fd);
}


//! Accepts, reads what is there without waiting, and resets the connection.
static void*
acceptor(void*)
{
	char buffer[4096];
	while (!sStop) {
		struct pollfd poller = { sListener, POLLIN, 0 };
		if (poll(&poller, 1, 100) <= 0)
			continue;
		int fd = accept(sListener, NULL, NULL);
		if (fd < 0) {
			snooze(100);
			continue;
		}
		atomic_add(&sAccepted, 1);
		recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT);
		reset_close(fd);
	}
	return NULL;
}


//! Connects, sends a burst, and resets: segments still arrive while the
//! sockets of both ends go away.
static void*
tcp_churn(void*)
{
	// One segment: enough for data to arrive while the sockets go away;
	// larger bursts piled up in the loopback's queue on one CPU faster
	// than its consumer thread freed them (the kernel ran low on memory).
	char burst[1024];
	memset(burst, 0x5a, sizeof(burst));
	struct sockaddr_in address = {};
	address.sin_len = sizeof(address);
	address.sin_family = AF_INET;
	address.sin_port = htons(sPort);
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	while (!sStop) {
		int fd = socket(AF_INET, SOCK_STREAM, 0);
		if (fd < 0) {
			atomic_add(&sConnectFailures, 1);
			snooze(1000);
			continue;
		}
		fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
		if (connect(fd, (struct sockaddr*)&address, sizeof(address)) != 0
			&& errno != EINPROGRESS) {
			atomic_add(&sConnectFailures, 1);
			close(fd);
			snooze(500);
			continue;
		}
		struct pollfd poller = { fd, POLLOUT, 0 };
		if (poll(&poller, 1, 1000) <= 0) {
			atomic_add(&sConnectTimeouts, 1);
			reset_close(fd);
			continue;
		}
		send(fd, burst, sizeof(burst), MSG_DONTWAIT);
		reset_close(fd);
		atomic_add(&sConnections, 1);
	}
	return NULL;
}


//! Raw ICMP sockets opened and closed: each incoming echo reply is
//! offered to every raw socket (socket_acquire() in ipv4.cpp).
static void*
raw_churn(void*)
{
	while (!sStop) {
		int fd = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
		if (fd < 0) {
			atomic_add(&sRawFailures, 1);
			snooze(1000);
			continue;
		}
		atomic_add(&sRawSockets, 1);
		snooze(system_time() % 200);
		close(fd);
	}
	return NULL;
}


static uint16
checksum(const void* data, size_t length)
{
	const uint16* words = (const uint16*)data;
	uint32 sum = 0;
	for (; length > 1; length -= 2)
		sum += *words++;
	if (length == 1)
		sum += *(const uint8*)words;
	sum = (sum >> 16) + (sum & 0xffff);
	sum += sum >> 16;
	return (uint16)~sum;
}


//! Echo requests to the loopback, so that replies keep arriving.
static void*
pinger(void*)
{
	int fd = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
	if (fd < 0)
		return NULL;
	struct sockaddr_in address = {};
	address.sin_len = sizeof(address);
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	uint16 sequence = 0;
	char reply[512];
	while (!sStop) {
		struct icmp packet = {};
		packet.icmp_type = ICMP_ECHO;
		packet.icmp_id = htons((uint16)find_thread(NULL));
		packet.icmp_seq = htons(sequence++);
		packet.icmp_cksum = checksum(&packet, sizeof(packet));
		if (sendto(fd, &packet, sizeof(packet), 0,
				(struct sockaddr*)&address, sizeof(address)) > 0) {
			atomic_add(&sPings, 1);
		}
		// wait for the reply (at most 10 ms), then drain: one echo in flight
		// per thread. Sending without waiting piled packets up in the
		// loopback's queue on one CPU until the kernel ran low on memory.
		struct pollfd poller = { fd, POLLIN, 0 };
		poll(&poller, 1, 10);
		while (recv(fd, reply, sizeof(reply), MSG_DONTWAIT) > 0)
			;
	}
	close(fd);
	return NULL;
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	sListener = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in address = {};
	address.sin_len = sizeof(address);
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t length = sizeof(address);
	if (sListener < 0
		|| bind(sListener, (struct sockaddr*)&address, sizeof(address)) != 0
		|| listen(sListener, 128) != 0
		|| getsockname(sListener, (struct sockaddr*)&address, &length)
			!= 0) {
		report("tcp_churn", false, "listener: %s", strerror(errno));
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}
	sPort = ntohs(address.sin_port);
	fcntl(sListener, F_SETFL, fcntl(sListener, F_GETFL) | O_NONBLOCK);

	// phase 1: TCP
	pthread_t threads[1 + kTcpThreads + kRawThreads + kPingThreads];
	int count = 0;
	pthread_create(&threads[count++], NULL, acceptor, NULL);
	for (int i = 0; i < kTcpThreads; i++)
		pthread_create(&threads[count++], NULL, tcp_churn, NULL);
	snooze(kDuration);
	sStop = true;
	for (int i = 0; i < count; i++)
		pthread_join(threads[i], NULL);
	close(sListener);

	// phase 2: raw sockets
	sStop = false;
	count = 0;
	for (int i = 0; i < kRawThreads; i++)
		pthread_create(&threads[count++], NULL, raw_churn, NULL);
	for (int i = 0; i < kPingThreads; i++)
		pthread_create(&threads[count++], NULL, pinger, NULL);
	snooze(kDuration);
	sStop = true;
	for (int i = 0; i < count; i++)
		pthread_join(threads[i], NULL);

	report("tcp_churn", sConnections > 100 && sAccepted > 100,
		"%" B_PRId32 " connections reset after a burst, %" B_PRId32
		" accepted, %" B_PRId32 " connects failed, %" B_PRId32 " timed out "
		"after 1 s, in %d s from %d threads",
		sConnections, sAccepted, sConnectFailures, sConnectTimeouts,
		(int)(kDuration / 1000000), kTcpThreads);
	report("raw_churn", sRawSockets > 100 && sPings > 100,
		"%" B_PRId32 " raw ICMP sockets opened and closed (%" B_PRId32
		" failed), %" B_PRId32 " pings sent meanwhile, in %d s",
		sRawSockets, sRawFailures, sPings, (int)(kDuration / 1000000));

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

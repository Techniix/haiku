/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	TCP window fixes from RenkuOS (relay M-22 a: Renku #1041, commits
	9426641ece and 134c39272d). Their regression tests are the host-side
	models imported with them (src/tests/add-ons/kernel/network/protocols/
	tcp/duplicate_ack_test.py, read_window_test.py), which fail on the old
	TCPEndpoint.cpp. This guest test is a smoke test of the same code paths:
	the loopback interface acknowledges at once, so the old bug (a window
	update counted as a duplicate acknowledgement while data is in flight)
	does not show here; it passed on the old code too.

	A 16 MB bulk transfer over the loopback interface to a reader with a
	small receive buffer that drains slowly, so that the window keeps
	closing and opening:

	  tcp_window.no_fast_recovery  the sender's slow start threshold
	                    (TCP_INFO tcpi_snd_ssthresh) is the same after the
	                    transfer as before it and never lower in between:
	                    the lossless loopback never enters fast recovery
	  tcp_window.data_intact  every byte arrived, in order
*/


#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <OS.h>


#define SUITE "tcp_window"

static const size_t kTotal = 16 * 1024 * 1024;
static const size_t kReadSize = 1536;
static const bigtime_t kReadPause = 150;
static const int kReceiveBuffer = 24 * 1024;

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[512];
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


static inline unsigned char
pattern(size_t offset)
{
	return (unsigned char)(offset * 7 + (offset >> 12));
}


struct Reader {
	int		socket;
	size_t	received;
	size_t	badAt;
	bool	bad;
};


static void*
read_slowly(void* cookie)
{
	Reader* reader = (Reader*)cookie;
	unsigned char buffer[kReadSize];
	while (true) {
		ssize_t bytes = recv(reader->socket, buffer, sizeof(buffer), 0);
		if (bytes <= 0)
			break;
		for (ssize_t i = 0; i < bytes; i++) {
			if (!reader->bad && buffer[i] != pattern(reader->received + i)) {
				reader->bad = true;
				reader->badAt = reader->received + i;
			}
		}
		reader->received += bytes;
		snooze(kReadPause);
	}
	return NULL;
}


static bool
read_info(int socket, tcp_info& info)
{
	socklen_t length = sizeof(info);
	memset(&info, 0, sizeof(info));
	return getsockopt(socket, IPPROTO_TCP, TCP_INFO, &info, &length) == 0;
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	int listener = socket(AF_INET, SOCK_STREAM, 0);
	// a small receive buffer (inherited by the accepted socket): the window
	// opens and closes all through the transfer, with data in flight
	int receiveBuffer = kReceiveBuffer;
	setsockopt(listener, SOL_SOCKET, SO_RCVBUF, &receiveBuffer,
		sizeof(receiveBuffer));
	sockaddr_in address = {};
	address.sin_len = sizeof(address);
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t length = sizeof(address);
	if (listener < 0
		|| bind(listener, (sockaddr*)&address, sizeof(address)) != 0
		|| listen(listener, 1) != 0
		|| getsockname(listener, (sockaddr*)&address, &length) != 0) {
		report("no_fast_recovery", false, "listening: %s", strerror(errno));
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}
	int sender = socket(AF_INET, SOCK_STREAM, 0);
	if (sender < 0
		|| connect(sender, (sockaddr*)&address, sizeof(address)) != 0) {
		report("no_fast_recovery", false, "connecting: %s", strerror(errno));
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}
	Reader reader = { accept(listener, NULL, NULL), 0, 0, false };

	tcp_info before;
	bool haveBefore = read_info(sender, before);

	pthread_t thread;
	pthread_create(&thread, NULL, read_slowly, &reader);

	bigtime_t start = system_time();
	unsigned char chunk[65536];
	size_t sent = 0;
	tcp_info lowest = before;
	while (sent < kTotal) {
		size_t size = min_c(sizeof(chunk), kTotal - sent);
		for (size_t i = 0; i < size; i++)
			chunk[i] = pattern(sent + i);
		ssize_t bytes = send(sender, chunk, size, 0);
		if (bytes <= 0)
			break;
		sent += bytes;
		tcp_info now;
		if (read_info(sender, now) && now.tcpi_snd_ssthresh
				< lowest.tcpi_snd_ssthresh) {
			lowest = now;
		}
	}
	tcp_info after;
	bool haveAfter = read_info(sender, after);
	shutdown(sender, SHUT_WR);
	pthread_join(thread, NULL);
	double seconds = (system_time() - start) / 1e6;

	report("no_fast_recovery", haveBefore && haveAfter
			&& after.tcpi_snd_ssthresh == before.tcpi_snd_ssthresh
			&& lowest.tcpi_snd_ssthresh == before.tcpi_snd_ssthresh,
		"slow start threshold %u before, %u after, lowest %u during the "
		"transfer (want unchanged); congestion window %u after; %.1f MB/s "
		"(information only)", before.tcpi_snd_ssthresh,
		after.tcpi_snd_ssthresh, lowest.tcpi_snd_ssthresh,
		after.tcpi_snd_cwnd, sent / seconds / 1e6);
	report("data_intact", sent == kTotal && reader.received == kTotal
			&& !reader.bad,
		"sent %zu, received %zu of %zu bytes%s", sent, reader.received, kTotal,
		reader.bad ? ", a wrong byte" : ", in order");
	if (reader.bad)
		printf("first wrong byte at %zu\n", reader.badAt);

	close(sender);
	close(reader.socket);
	close(listener);
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * MCAST_JOIN_GROUP and MCAST_LEAVE_GROUP (RFC 3678, struct group_req) on a
 * UDP socket under Renguin (static glibc program; batch 20, found through
 * LTP accept02). Linux's group_req holds a sockaddr_storage in Linux's
 * layout, which Renguin converts for Haiku; before, both options were
 * ENOPROTOOPT. The harness has no network card, so a join may fail on the
 * machine itself: the check is that the group_req form gives the answer the
 * classic ip_mreq form (IP_ADD_MEMBERSHIP) gives for the same group. One
 * line per part that worked, then "ok".
 *
 *  group   MCAST_JOIN_GROUP answers as IP_ADD_MEMBERSHIP does (not
 *          ENOPROTOOPT); after a join, MCAST_LEAVE_GROUP succeeds
 *  short   a group_req shorter than Linux's (136 bytes) is EINVAL
 */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>


#define CHECK(condition, ...) \
	do { \
		if (!(condition)) { \
			printf("FAIL %s:%d: ", __func__, __LINE__); \
			printf(__VA_ARGS__); \
			printf(" (errno %d %s)\n", errno, strerror(errno)); \
			exit(1); \
		} \
	} while (0)


static const char* kGroup = "224.0.0.251";


static void
test_group(void)
{
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	CHECK(fd >= 0, "socket");

	struct ip_mreq classic;
	memset(&classic, 0, sizeof(classic));
	classic.imr_multiaddr.s_addr = inet_addr(kGroup);
	classic.imr_interface.s_addr = htonl(INADDR_ANY);
	int classicResult = setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP,
		&classic, sizeof(classic));
	int classicError = classicResult == 0 ? 0 : errno;
	if (classicResult == 0) {
		CHECK(setsockopt(fd, IPPROTO_IP, IP_DROP_MEMBERSHIP, &classic,
			sizeof(classic)) == 0, "IP_DROP_MEMBERSHIP");
	}

	struct group_req request;
	memset(&request, 0, sizeof(request));
	request.gr_interface = 0;
	struct sockaddr_in* group = (struct sockaddr_in*)&request.gr_group;
	group->sin_family = AF_INET;
	group->sin_addr.s_addr = inet_addr(kGroup);
	int result = setsockopt(fd, IPPROTO_IP, MCAST_JOIN_GROUP, &request,
		sizeof(request));
	int error = result == 0 ? 0 : errno;
	CHECK(error != ENOPROTOOPT, "MCAST_JOIN_GROUP is ENOPROTOOPT");
	CHECK(error == classicError, "MCAST_JOIN_GROUP: %d (%s), "
		"IP_ADD_MEMBERSHIP: %d (%s)", error, strerror(error), classicError,
		strerror(classicError));
	if (result == 0) {
		CHECK(setsockopt(fd, IPPROTO_IP, MCAST_LEAVE_GROUP, &request,
			sizeof(request)) == 0, "MCAST_LEAVE_GROUP");
	}
	close(fd);
	printf("group\n");
}


static void
test_short(void)
{
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	CHECK(fd >= 0, "socket");
	struct group_req request;
	memset(&request, 0, sizeof(request));
	errno = 0;
	CHECK(setsockopt(fd, IPPROTO_IP, MCAST_JOIN_GROUP, &request, 8) == -1
		&& errno == EINVAL, "an 8-byte group_req");
	close(fd);
	printf("short\n");
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	test_group();
	test_short();
	printf("ok\n");
	return 0;
}

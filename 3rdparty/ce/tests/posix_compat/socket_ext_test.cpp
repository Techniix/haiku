/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test for getpeereid() (libbsd) and for POLLRDHUP/EPOLLRDHUP:
	a peer's shutdown(SHUT_WR) is reported as POLLIN | POLLRDHUP without
	POLLHUP, by poll() and epoll, on TCP and UNIX stream sockets, as on
	Linux; POLLHUP once both directions are shut.
	Output format: see 3rdparty/ce/README.md.
*/

#define _DEFAULT_SOURCE
	// getpeereid() in the bsd <unistd.h>

#include <sys/epoll.h>

#include <OS.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <unix_credentials.h>

#include <string>


#define SUITE "socket_ext"


static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[256];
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


static short
poll_now(int fd, short events, int timeout = 0)
{
	struct pollfd pfd = { fd, events, 0 };
	int result = poll(&pfd, 1, timeout);
	if (result < 0)
		return -1;
	return pfd.revents;
}


static uint32_t
epoll_now(int fd, uint32_t events, int timeout = 0)
{
	int ep = epoll_create1(0);
	struct epoll_event event = {};
	event.events = events;
	event.data.fd = fd;
	epoll_ctl(ep, EPOLL_CTL_ADD, fd, &event);
	struct epoll_event out = {};
	int count = epoll_wait(ep, &out, 1, timeout);
	close(ep);
	return count == 1 ? out.events : 0;
}


// #pragma mark - connections


static void
tcp_pair(int fds[2])
{
	int listener = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in address = {};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bind(listener, (struct sockaddr*)&address, sizeof(address));
	socklen_t length = sizeof(address);
	getsockname(listener, (struct sockaddr*)&address, &length);
	listen(listener, 1);
	fds[0] = socket(AF_INET, SOCK_STREAM, 0);
	connect(fds[0], (struct sockaddr*)&address, sizeof(address));
	fds[1] = accept(listener, NULL, NULL);
	close(listener);
}


static void
unix_pair(int fds[2])
{
	socketpair(AF_UNIX, SOCK_STREAM, 0, fds);
}


struct DelayedShutdown {
	int			fd;
	bigtime_t	delay;
};


static void*
shutdown_later(void* data)
{
	DelayedShutdown* args = (DelayedShutdown*)data;
	snooze(args->delay);
	shutdown(args->fd, SHUT_WR);
	return NULL;
}


static void
test_half_close(const char* kind, void (*makePair)(int[2]))
{
	char name[64];
	int fds[2];
	makePair(fds);
	int local = fds[0], peer = fds[1];

	short revents = poll_now(local, POLLIN | POLLRDHUP);
	snprintf(name, sizeof(name), "%s_idle", kind);
	report(name, revents == 0, "revents %#x (want 0)", revents);

	// Data, then the peer's half-close: readable, RDHUP, no HUP, even
	// while the data is still queued.
	write(peer, "abc", 3);
	shutdown(peer, SHUT_WR);
	snooze(50000);
	revents = poll_now(local, POLLIN | POLLRDHUP | POLLOUT);
	snprintf(name, sizeof(name), "%s_rdhup_with_data", kind);
	report(name, revents == (POLLIN | POLLRDHUP | POLLOUT),
		"revents %#x (want POLLIN|POLLRDHUP|POLLOUT %#x, no POLLHUP %#x)",
		revents, POLLIN | POLLRDHUP | POLLOUT, POLLHUP);

	uint32_t events = epoll_now(local, EPOLLIN | EPOLLRDHUP);
	snprintf(name, sizeof(name), "%s_epoll_rdhup", kind);
	report(name, events == (EPOLLIN | EPOLLRDHUP),
		"events %#x (want EPOLLIN|EPOLLRDHUP %#x)", events,
		EPOLLIN | EPOLLRDHUP);

	// Not asked for, not reported.
	revents = poll_now(local, POLLIN);
	snprintf(name, sizeof(name), "%s_rdhup_only_if_requested", kind);
	report(name, revents == POLLIN, "revents %#x (want POLLIN)", revents);

	char buffer[16];
	ssize_t first = read(local, buffer, sizeof(buffer));
	ssize_t second = read(local, buffer, sizeof(buffer));
	revents = poll_now(local, POLLIN | POLLRDHUP);
	snprintf(name, sizeof(name), "%s_eof_still_rdhup", kind);
	report(name, first == 3 && second == 0
			&& revents == (POLLIN | POLLRDHUP),
		"read %zd then %zd, revents %#x", first, second, revents);

	// The other direction still works.
	ssize_t written = write(local, "reply", 5);
	ssize_t received = read(peer, buffer, sizeof(buffer));
	snprintf(name, sizeof(name), "%s_reply_after_half_close", kind);
	report(name, written == 5 && received == 5, "wrote %zd, peer read %zd",
		written, received);

	// Both directions shut: now POLLHUP too.
	shutdown(local, SHUT_WR);
	snooze(50000);
	revents = poll_now(local, POLLIN | POLLRDHUP);
	snprintf(name, sizeof(name), "%s_hup_both_shut", kind);
	report(name, (revents & (POLLHUP | POLLRDHUP | POLLIN))
			== (POLLHUP | POLLRDHUP | POLLIN),
		"revents %#x (want POLLIN|POLLRDHUP|POLLHUP)", revents);
	close(local);
	close(peer);

	// A blocked poll() and epoll_wait() are woken by the half-close.
	makePair(fds);
	local = fds[0];
	peer = fds[1];
	DelayedShutdown args = { peer, 100000 };
	pthread_t thread;
	pthread_create(&thread, NULL, shutdown_later, &args);
	bigtime_t start = system_time();
	revents = poll_now(local, POLLRDHUP, 5000);
	bigtime_t waited = system_time() - start;
	pthread_join(thread, NULL);
	snprintf(name, sizeof(name), "%s_poll_woken", kind);
	report(name, revents == POLLRDHUP && waited >= 80000 && waited < 4000000,
		"revents %#x after %lld us", revents, (long long)waited);
	close(local);
	close(peer);

	makePair(fds);
	local = fds[0];
	peer = fds[1];
	args.fd = peer;
	pthread_create(&thread, NULL, shutdown_later, &args);
	start = system_time();
	events = epoll_now(local, EPOLLRDHUP, 5000);
	waited = system_time() - start;
	pthread_join(thread, NULL);
	snprintf(name, sizeof(name), "%s_epoll_woken", kind);
	report(name, events == EPOLLRDHUP && waited >= 80000
			&& waited < 4000000,
		"events %#x after %lld us", events, (long long)waited);
	close(local);
	close(peer);

	// The peer closing: RDHUP; HUP for UNIX sockets (the connection is gone)
	// and once our side is shut for TCP too, as on Linux.
	makePair(fds);
	local = fds[0];
	peer = fds[1];
	close(peer);
	snooze(50000);
	revents = poll_now(local, POLLIN | POLLRDHUP);
	snprintf(name, sizeof(name), "%s_peer_closed", kind);
	bool isUnix = strcmp(kind, "unix") == 0;
	short want = POLLIN | POLLRDHUP | (isUnix ? POLLHUP : 0);
	report(name, (revents & ~POLLERR) == want,
		"revents %#x (want %#x)", revents, want);
	close(local);
}


// #pragma mark - getpeereid


static void
test_getpeereid()
{
	int fds[2];
	unix_pair(fds);
	uid_t uid = 12345;
	gid_t gid = 12345;
	int result = getpeereid(fds[0], &uid, &gid);
	report("getpeereid_socketpair", result == 0 && uid == geteuid()
			&& gid == getegid(),
		"result %d, uid %d gid %d (want %d %d)", result, (int)uid, (int)gid,
		(int)geteuid(), (int)getegid());
	close(fds[0]);
	close(fds[1]);

	// A listening socket's accepted connection and the connecting side.
	char path[64];
	snprintf(path, sizeof(path), "/tmp/ce-peereid-%d", (int)getpid());
	unlink(path);
	int listener = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un address = {};
	address.sun_family = AF_UNIX;
	strlcpy(address.sun_path, path, sizeof(address.sun_path));
	bind(listener, (struct sockaddr*)&address, sizeof(address));
	listen(listener, 1);
	int client = socket(AF_UNIX, SOCK_STREAM, 0);
	connect(client, (struct sockaddr*)&address, sizeof(address));
	int server = accept(listener, NULL, NULL);
	uid_t serverUID = 1, clientUID = 1;
	gid_t serverGID = 1, clientGID = 1;
	int serverResult = getpeereid(server, &serverUID, &serverGID);
	int clientResult = getpeereid(client, &clientUID, &clientGID);
	report("getpeereid_connected", serverResult == 0 && clientResult == 0
			&& serverUID == geteuid() && clientUID == geteuid()
			&& serverGID == getegid() && clientGID == getegid(),
		"server %d (%d/%d), client %d (%d/%d)", serverResult,
		(int)serverUID, (int)serverGID, clientResult, (int)clientUID,
		(int)clientGID);

	errno = 0;
	result = getpeereid(listener, &uid, &gid);
	report("getpeereid_listener", result == -1 && errno == ENOTCONN,
		"result %d, errno %s (want ENOTCONN)", result, strerror(errno));
	close(server);
	close(client);
	close(listener);
	unlink(path);

	int unconnected = socket(AF_UNIX, SOCK_STREAM, 0);
	errno = 0;
	result = getpeereid(unconnected, &uid, &gid);
	report("getpeereid_unconnected", result == -1 && errno == ENOTCONN,
		"result %d, errno %s (want ENOTCONN)", result, strerror(errno));
	close(unconnected);

	int datagram[2];
	socketpair(AF_UNIX, SOCK_DGRAM, 0, datagram);
	errno = 0;
	result = getpeereid(datagram[0], &uid, &gid);
	report("getpeereid_datagram", result == -1 && errno == EINVAL,
		"result %d, errno %s (want EINVAL)", result, strerror(errno));
	close(datagram[0]);
	close(datagram[1]);

	int tcp[2];
	tcp_pair(tcp);
	errno = 0;
	result = getpeereid(tcp[0], &uid, &gid);
	report("getpeereid_tcp", result == -1 && errno == EINVAL,
		"result %d, errno %s (want EINVAL)", result, strerror(errno));
	close(tcp[0]);
	close(tcp[1]);

	int pipeFDs[2];
	pipe(pipeFDs);
	errno = 0;
	result = getpeereid(pipeFDs[0], &uid, &gid);
	report("getpeereid_not_socket", result == -1 && errno == ENOTSOCK,
		"result %d, errno %s (want ENOTSOCK)", result, strerror(errno));
	close(pipeFDs[0]);
	close(pipeFDs[1]);
}


// #pragma mark - POLLRDHUP on other descriptors


static void
test_other_descriptors()
{
	// Only stream sockets report it: never a pipe, a regular file or a
	// datagram socket, as on Linux.
	int pipeFDs[2];
	pipe(pipeFDs);
	close(pipeFDs[1]);
	short revents = poll_now(pipeFDs[0], POLLIN | POLLRDHUP);
	report("pipe_no_rdhup", (revents & POLLRDHUP) == 0
			&& (revents & POLLHUP) != 0,
		"revents %#x (want POLLHUP, no POLLRDHUP)", revents);
	close(pipeFDs[0]);

	int file = open("/boot/system/lib/libroot.so", O_RDONLY);
	revents = poll_now(file, POLLIN | POLLRDHUP);
	report("file_no_rdhup", revents == POLLIN,
		"revents %#x (want POLLIN)", revents);
	close(file);

	int udp = socket(AF_INET, SOCK_DGRAM, 0);
	revents = poll_now(udp, POLLIN | POLLOUT | POLLRDHUP);
	report("udp_no_rdhup", (revents & POLLRDHUP) == 0,
		"revents %#x", revents);
	close(udp);
}


// #pragma mark - SCM_RIGHTS on stream sockets (fix/unix-scm-rights-boundary)


//! The number of open descriptors of this team (0 .. 4095)
static int
open_descriptors()
{
	int count = 0;
	for (int fd = 0; fd < 4096; fd++) {
		if (fcntl(fd, F_GETFD) != -1)
			count++;
	}
	return count;
}


/*!	Sends \a data with \a count new descriptors: duplicates of \a source
	(or of /dev/null when it is -1); 0 or errno
*/
static int
send_with_fds(int socket, const char* data, int count, int source = -1)
{
	int fds[64];
	for (int i = 0; i < count; i++)
		fds[i] = source >= 0 ? dup(source) : open("/dev/null", O_RDONLY);
	char control[CMSG_SPACE(sizeof(fds))];
	memset(control, 0, sizeof(control));
	struct iovec iov = { (void*)data, strlen(data) };
	struct msghdr message = {};
	message.msg_iov = &iov;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = CMSG_SPACE(count * sizeof(int));
	struct cmsghdr* header = CMSG_FIRSTHDR(&message);
	header->cmsg_level = SOL_SOCKET;
	header->cmsg_type = SCM_RIGHTS;
	header->cmsg_len = CMSG_LEN(count * sizeof(int));
	memcpy(CMSG_DATA(header), fds, count * sizeof(int));
	ssize_t sent = sendmsg(socket, &message, 0);
	int error = sent < 0 ? errno : 0;
	for (int i = 0; i < count; i++)
		close(fds[i]);
	return error;
}


struct Received {
	std::string data;
	int fds = 0;
	bool truncated = false;
	int error = 0;
};


/*!	One recvmsg with room for \a room descriptors (libwayland has 28); the
	descriptors received are closed
*/
static Received
receive_with_fds(int socket, int room)
{
	Received received;
	char buffer[256];
	char control[CMSG_SPACE(64 * sizeof(int))];
	memset(control, 0, sizeof(control));
	struct iovec iov = { buffer, sizeof(buffer) };
	struct msghdr message = {};
	message.msg_iov = &iov;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = CMSG_SPACE(room * sizeof(int));
	ssize_t bytes = recvmsg(socket, &message, MSG_DONTWAIT);
	if (bytes < 0) {
		received.error = errno;
		return received;
	}
	received.data.assign(buffer, bytes);
	received.truncated = (message.msg_flags & MSG_CTRUNC) != 0;
	for (struct cmsghdr* header = CMSG_FIRSTHDR(&message); header != NULL;
			header = CMSG_NXTHDR(&message, header)) {
		if (header->cmsg_level != SOL_SOCKET
			|| header->cmsg_type != SCM_RIGHTS) {
			continue;
		}
		int count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
		int* fds = (int*)CMSG_DATA(header);
		for (int i = 0; i < count; i++)
			close(fds[i]);
		received.fds += count;
	}
	return received;
}


/*!	fix/unix-scm-rights-boundary: Haiku merged the descriptors of several
	writes into one read of a stream socket, so a reader with room for 28
	(libwayland) lost some (truncated) and its data and descriptors went out
	of step (Xwayland was killed with "file descriptor expected"). As on
	Linux, a read now stops before a second write that carries descriptors.
	A single write with more descriptors than the reader has room for still
	delivers the descriptors that fit with MSG_CTRUNC, and closes the rest
	(they are not leaked). A full descriptor table is handled the same way:
	the data is delivered, not lost.
*/
static void
test_scm_rights_boundary()
{
	int pair[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
		report("scm_rights_boundary", false, "socketpair: %s",
			strerror(errno));
		return;
	}
	int baseline = open_descriptors();
	int first = send_with_fds(pair[0], "AAAA", 20);
	int second = send_with_fds(pair[0], "BBBB", 20);
	Received one = receive_with_fds(pair[1], 28);
	Received two = receive_with_fds(pair[1], 28);
	report("scm_rights_boundary", first == 0 && second == 0
			&& one.data == "AAAA" && one.fds == 20 && !one.truncated
			&& two.data == "BBBB" && two.fds == 20 && !two.truncated,
		"two writes with 20 descriptors each, reads with room for 28: "
		"\"%s\" with %d%s, then \"%s\" with %d%s (want \"AAAA\" 20, "
		"\"BBBB\" 20, none truncated)", one.data.c_str(), one.fds,
		one.truncated ? " TRUNCATED" : "", two.data.c_str(), two.fds,
		two.truncated ? " TRUNCATED" : "");

	// a write without descriptors after one with: may join the first read
	// (as on Linux), but not cross into the next write with descriptors
	first = send_with_fds(pair[0], "CCCC", 4);
	write(pair[0], "DDDD", 4);
	second = send_with_fds(pair[0], "EEEE", 4);
	Received three = receive_with_fds(pair[1], 28);
	Received four = receive_with_fds(pair[1], 28);
	report("scm_rights_boundary_mixed", first == 0 && second == 0
			&& three.fds == 4 && three.data.find("EEEE") == std::string::npos
			&& three.data.compare(0, 4, "CCCC") == 0
			&& (three.data + four.data) == "CCCCDDDDEEEE"
			&& four.fds == 4,
		"\"%s\" with %d, then \"%s\" with %d (want CCCC[DDDD] with 4, the "
		"rest with 4)", three.data.c_str(), three.fds, four.data.c_str(),
		four.fds);

	// one write with 30 descriptors (of a pipe's write end), room for 28
	// (a message carries at most 32 on Haiku): the data comes with the 28
	// that fit and MSG_CTRUNC, as on Linux; the other 2 are closed (after
	// closing the 28, the pipe's reader sees the end of the file)
	int pipeFDs[2];
	pipe(pipeFDs);
	int third = send_with_fds(pair[0], "FFFF", 30, pipeFDs[1]);
	close(pipeFDs[1]);
	Received five = receive_with_fds(pair[1], 28);
	fcntl(pipeFDs[0], F_SETFL, O_NONBLOCK);
	char byte;
	bool closedAll = read(pipeFDs[0], &byte, 1) == 0;
	close(pipeFDs[0]);
	close(pair[0]);
	close(pair[1]);
	snooze(100000);
	int after = open_descriptors();
	report("scm_rights_truncated", third == 0 && five.truncated
			&& five.fds == 28 && five.data == "FFFF" && closedAll
			&& after == baseline - 2,
		"one write with 30 (send error %s), room for 28: \"%s\" with %d, "
		"MSG_CTRUNC %s, error %s; the passed pipe end %s; descriptors open "
		"%d after, %d before (want FFFF with 28 and MSG_CTRUNC, 2 fewer "
		"open: the pair)", strerror(third), five.data.c_str(), five.fds,
		five.truncated ? "set" : "NOT set", strerror(five.error),
		closedAll ? "closed everywhere" : "STILL OPEN (leaked)", after,
		baseline);

	// the receiver's descriptor table is nearly full: the data still comes
	// with the descriptors that fit and MSG_CTRUNC (Linux), the others
	// are closed, and the next message is intact
	baseline = open_descriptors();
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0)
		return;
	pipe(pipeFDs);
	int sent = send_with_fds(pair[0], "GGGG", 20, pipeFDs[1]);
	close(pipeFDs[1]);
	int next = send_with_fds(pair[0], "HHHH", 2);
	int highest = 0;
	for (int fd = 0; fd < 4096; fd++) {
		if (fcntl(fd, F_GETFD) != -1)
			highest = fd;
	}
	struct rlimit saved;
	getrlimit(RLIMIT_NOFILE, &saved);
	struct rlimit tight = saved;
	tight.rlim_cur = highest + 4;
		// room for 3 descriptors after the highest one (and any free
		// slot below it)
	int room = (int)tight.rlim_cur - open_descriptors();
	bool limited = setrlimit(RLIMIT_NOFILE, &tight) == 0;
	Received full = receive_with_fds(pair[1], 28);
	setrlimit(RLIMIT_NOFILE, &saved);
	Received following = receive_with_fds(pair[1], 28);
	fcntl(pipeFDs[0], F_SETFL, O_NONBLOCK);
	closedAll = read(pipeFDs[0], &byte, 1) == 0;
	close(pipeFDs[0]);
	close(pair[0]);
	close(pair[1]);
	snooze(100000);
	after = open_descriptors();
	report("scm_rights_table_full", sent == 0 && next == 0 && limited
			&& full.data == "GGGG" && full.truncated && full.fds == room
			&& closedAll && following.data == "HHHH" && following.fds == 2
			&& after == baseline,
		"limit %s; with room for %d: \"%s\" with %d, MSG_CTRUNC %s, error %s; "
		"the passed pipe end %s; next: \"%s\" with %d; descriptors open %d "
		"after, %d before (want GGGG with that many and MSG_CTRUNC, "
		"closed, then HHHH with 2, none leaked)",
		limited ? "set" : "NOT set", room, full.data.c_str(), full.fds,
		full.truncated ? "set" : "NOT set", strerror(full.error),
		closedAll ? "closed everywhere" : "STILL OPEN (leaked)",
		following.data.c_str(), following.fds, after, baseline);
}


// #pragma mark - credentials and MSG_PEEK (fix/unix-creds-boundary)


struct CredentialsReceived {
	std::string data;
	pid_t pid = -1;
		// -1: no credentials
	int fds = 0;
	int error = 0;
};


/*!	One recvmsg of at most \a size bytes with room for the credentials and
	8 descriptors; the descriptors received are closed
*/
static CredentialsReceived
receive_credentials(int socket, size_t size, int flags = 0)
{
	CredentialsReceived received;
	char buffer[256];
	char control[CMSG_SPACE(sizeof(ucred)) + CMSG_SPACE(8 * sizeof(int))];
	memset(control, 0, sizeof(control));
	struct iovec iov = { buffer, size < sizeof(buffer) ? size : sizeof(buffer) };
	struct msghdr message = {};
	message.msg_iov = &iov;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = sizeof(control);
	ssize_t bytes = recvmsg(socket, &message, flags | MSG_DONTWAIT);
	if (bytes < 0) {
		received.error = errno;
		return received;
	}
	received.data.assign(buffer, bytes);
	for (struct cmsghdr* header = CMSG_FIRSTHDR(&message); header != NULL;
			header = CMSG_NXTHDR(&message, header)) {
		if (header->cmsg_level != SOL_SOCKET)
			continue;
		if (header->cmsg_type == SCM_CREDENTIALS_PRIVATE) {
			ucred credentials;
			memcpy(&credentials, CMSG_DATA(header), sizeof(credentials));
			received.pid = credentials.pid;
		} else if (header->cmsg_type == SCM_RIGHTS) {
			int count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
			int* fds = (int*)CMSG_DATA(header);
			for (int i = 0; i < count; i++)
				close(fds[i]);
			received.fds += count;
		}
	}
	return received;
}


//! Writes \a data to \a socket from a child process; returns its pid
static pid_t
write_from_child(int socket, const char* data)
{
	pid_t child = fork();
	if (child == 0) {
		write(socket, data, strlen(data));
		_exit(0);
	}
	if (child > 0)
		waitpid(child, NULL, 0);
	return child;
}


/*!	fix/unix-creds-boundary: with SO_PASSCRED_PRIVATE, a stream read
	joined the writes of different senders and returned the first one's
	credentials for all of the data (in the remainder case: the second
	sender's for data the first wrote). As on Linux, a read now never joins
	writes with different credentials; data left over from a partly read
	write comes without credentials and is not joined with a later write.
	Also (review of #137, finding 1): MSG_PEEK clones only the ancillary
	data of the bytes it returns.
*/
static void
test_credentials_boundary()
{
	int pair[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
		report("scm_creds_glue", false, "socketpair: %s", strerror(errno));
		return;
	}
	int on = 1;
	setsockopt(pair[1], SOL_SOCKET, SO_PASSCRED_PRIVATE, &on, sizeof(on));
	pid_t self = getpid();

	// two senders, one after the other
	write(pair[0], "PPPP", 4);
	pid_t child = write_from_child(pair[0], "CCCC");
	CredentialsReceived one = receive_credentials(pair[1], 64);
	CredentialsReceived two = receive_credentials(pair[1], 64);
	report("scm_creds_glue", child > 0 && one.data == "PPPP"
			&& one.pid == self && two.data == "CCCC" && two.pid == child,
		"\"%s\" from %d, then \"%s\" from %d (want PPPP from %d, then CCCC "
		"from %d)", one.data.c_str(), (int)one.pid, two.data.c_str(),
		(int)two.pid, (int)self, (int)child);

	// the rest of a partly read write, then another sender's write
	write(pair[0], "PPPPpppp", 8);
	child = write_from_child(pair[0], "CCCC");
	CredentialsReceived first = receive_credentials(pair[1], 4);
	CredentialsReceived rest = receive_credentials(pair[1], 64);
	CredentialsReceived next = receive_credentials(pair[1], 64);
	report("scm_creds_remainder", child > 0 && first.data == "PPPP"
			&& first.pid == self && rest.data == "pppp"
			&& (rest.pid == -1 || rest.pid == self)
			&& next.data == "CCCC" && next.pid == child,
		"\"%s\" from %d, \"%s\" from %d, \"%s\" from %d (want PPPP from %d, "
		"pppp from none or %d, CCCC from %d)", first.data.c_str(),
		(int)first.pid, rest.data.c_str(), (int)rest.pid, next.data.c_str(),
		(int)next.pid, (int)self, (int)self, (int)child);

	// MSG_PEEK: credentials-only writes at 0 and 15, descriptors at 25
	char fifteen[16], ten[11];
	memset(fifteen, 'a', 15);
	fifteen[15] = '\0';
	memset(ten, 'b', 10);
	ten[10] = '\0';
	write(pair[0], fifteen, 15);
	write(pair[0], ten, 10);
	int sent = send_with_fds(pair[0], "CCCC", 2);
	CredentialsReceived peeked = receive_credentials(pair[1], 64, MSG_PEEK);
	CredentialsReceived read = receive_credentials(pair[1], 64);
	CredentialsReceived last = receive_credentials(pair[1], 64);
	report("scm_peek_offsets", sent == 0 && peeked.data.size() == 25
			&& peeked.fds == 0 && peeked.pid == self
			&& read.data == peeked.data && read.fds == 0
			&& last.data == "CCCC" && last.fds == 2,
		"peek %d bytes with %d descriptors, read %d with %d, then \"%s\" "
		"with %d (want 25/0, 25/0, CCCC/2)", (int)peeked.data.size(),
		peeked.fds, (int)read.data.size(), read.fds, last.data.c_str(),
		last.fds);

	close(pair[0]);
	close(pair[1]);
}


/*!	fix/unix-creds-boundary (review of #137, finding 3): when the control
	data cannot be copied to the caller (EFAULT), the descriptors already
	installed for it are closed, not left in the caller's table.
*/
static void
test_recvmsg_fault()
{
	int pair[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
		report("recvmsg_fault_closes", false, "socketpair: %s",
			strerror(errno));
		return;
	}
	int pipeFDs[2];
	pipe(pipeFDs);
	int before = open_descriptors();
	int sent = send_with_fds(pair[0], "FFFF", 4, pipeFDs[1]);
	close(pipeFDs[1]);
	before--;
		// the pipe's write end, closed above

	void* readOnly = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS,
		-1, 0);
	char buffer[16];
	struct iovec iov = { buffer, sizeof(buffer) };
	struct msghdr message = {};
	message.msg_iov = &iov;
	message.msg_iovlen = 1;
	message.msg_control = readOnly;
	message.msg_controllen = CMSG_SPACE(8 * sizeof(int));
	ssize_t bytes = recvmsg(pair[1], &message, MSG_DONTWAIT);
	int error = bytes < 0 ? errno : 0;
	int after = open_descriptors();
	fcntl(pipeFDs[0], F_SETFL, O_NONBLOCK);
	char byte;
	bool closedAll = read(pipeFDs[0], &byte, 1) == 0;
	munmap(readOnly, 4096);
	close(pipeFDs[0]);
	close(pair[0]);
	close(pair[1]);
	report("recvmsg_fault_closes", sent == 0 && readOnly != MAP_FAILED
			&& bytes < 0 && error == EFAULT && after == before && closedAll,
		"recvmsg into a read-only control buffer: %zd (%s); descriptors open "
		"%d after, %d before; the passed pipe end %s (want EFAULT, none "
		"left open)", bytes, strerror(error), after, before,
		closedAll ? "closed everywhere" : "STILL OPEN (leaked)");
}


int
main()
{
	printf("CE-SUITE " SUITE " START\n");
	fflush(stdout);

	report("pollrdhup_value", POLLRDHUP == 0x2000 && EPOLLRDHUP == 0x2000,
		"POLLRDHUP %#x", POLLRDHUP);

	test_getpeereid();
	test_half_close("tcp", tcp_pair);
	test_half_close("unix", unix_pair);
	test_other_descriptors();
	test_scm_rights_boundary();
	test_credentials_boundary();
	test_recvmsg_fault();

	printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
	fflush(stdout);
	return sFailures == 0 ? 0 : 1;
}

/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * SO_PASSCRED and SCM_CREDENTIALS on AF_UNIX sockets under Renguin (static
 * glibc program; batch 16). Chromium's zygote learns the real process id of
 * each child it forks this way: the child sends a ping over a socket whose
 * receiving end has SO_PASSCRED, and the browser reads the child's pid from
 * the SCM_CREDENTIALS the kernel attached ("Did not receive ping from
 * zygote child" before). crashpad's handler checks the same credentials.
 * One line per part that worked, then "ok".
 *
 *  option      getsockopt(SO_PASSCRED) reads back 0, then 1 once set
 *  seqpacket   a forked child sends a message with no control data over a
 *              SOCK_SEQPACKET pair (as the zygote child does); the receiver
 *              gets SCM_CREDENTIALS with the child's pid and the program's
 *              own uid and gid (as getuid()/getgid() report them)
 *  off         a receiver without SO_PASSCRED gets no control message
 *  rights      SCM_RIGHTS with credentials: both arrive, the descriptor
 *              works
 *  stream      a socket accepted from a listener with SO_PASSCRED has it
 *              too, and a client's data carries its credentials
 *  dgram       a SOCK_DGRAM pair carries them as well
 *  peercred    SO_PEERCRED's uid and gid are the ones getuid()/getgid()
 *              report (Renga's user is 1000 to Linux programs)
 *  explicit    a sender may pass SCM_CREDENTIALS with its own pid, uid
 *              and gid (they arrive); another pid is EPERM, unless the
 *              program runs as root (Linux lets CAP_SYS_ADMIN send any)
 *  ctrunc      a receiver whose control buffer has no room for the
 *              credentials gets the data with MSG_CTRUNC
 */

#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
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


static void
enable(int fd)
{
	int on = 1;
	CHECK(setsockopt(fd, SOL_SOCKET, SO_PASSCRED, &on, sizeof(on)) == 0,
		"setsockopt SO_PASSCRED");
}


/*!	Receives one message on \a fd; returns its length, sets \a _pid (-1 if
	no SCM_CREDENTIALS came), \a _uid, \a _gid, and \a _fd (-1 if no
	SCM_RIGHTS). \a _credentialsFirst tells whether the credentials were
	the first control message.
*/
static ssize_t
receive(int fd, char* buffer, size_t size, pid_t* _pid, uid_t* _uid,
	gid_t* _gid, int* _fd, int* _credentialsFirst)
{
	union {
		char space[CMSG_SPACE(sizeof(struct ucred)) + CMSG_SPACE(sizeof(int) * 4)];
		struct cmsghdr align;
	} control;
	struct iovec vector = { buffer, size };
	struct msghdr message;
	memset(&message, 0, sizeof(message));
	message.msg_iov = &vector;
	message.msg_iovlen = 1;
	message.msg_control = control.space;
	message.msg_controllen = sizeof(control.space);
	ssize_t length = recvmsg(fd, &message, 0);
	*_pid = -1;
	*_fd = -1;
	if (_credentialsFirst != NULL)
		*_credentialsFirst = 0;
	if (length < 0)
		return length;
	int index = 0;
	for (struct cmsghdr* header = CMSG_FIRSTHDR(&message); header != NULL;
			header = CMSG_NXTHDR(&message, header), index++) {
		if (header->cmsg_level != SOL_SOCKET)
			continue;
		if (header->cmsg_type == SCM_CREDENTIALS
			&& header->cmsg_len == CMSG_LEN(sizeof(struct ucred))) {
			struct ucred credentials;
			memcpy(&credentials, CMSG_DATA(header), sizeof(credentials));
			*_pid = credentials.pid;
			*_uid = credentials.uid;
			*_gid = credentials.gid;
			if (index == 0 && _credentialsFirst != NULL)
				*_credentialsFirst = 1;
		} else if (header->cmsg_type == SCM_RIGHTS)
			memcpy(_fd, CMSG_DATA(header), sizeof(int));
	}
	return length;
}


static void
test_option(void)
{
	int pair[2];
	CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) == 0, "socketpair");
	int value = -1;
	socklen_t length = sizeof(value);
	CHECK(getsockopt(pair[0], SOL_SOCKET, SO_PASSCRED, &value, &length) == 0
		&& value == 0, "SO_PASSCRED before: %d", value);
	enable(pair[0]);
	value = -1;
	length = sizeof(value);
	CHECK(getsockopt(pair[0], SOL_SOCKET, SO_PASSCRED, &value, &length) == 0
		&& value == 1, "SO_PASSCRED after: %d", value);
	close(pair[0]);
	close(pair[1]);
	printf("option\n");
}


static void
test_seqpacket(void)
{
	int pair[2];
	CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) == 0, "socketpair");
	enable(pair[0]);
	pid_t child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		close(pair[0]);
		const char ping[] = "PING";
		// plain send(): no control data, as Chromium's zygote child
		_exit(send(pair[1], ping, sizeof(ping), 0) == sizeof(ping) ? 0 : 1);
	}
	close(pair[1]);
	char buffer[16];
	pid_t pid;
	uid_t uid = 12345;
	gid_t gid = 12345;
	int fd;
	ssize_t length = receive(pair[0], buffer, sizeof(buffer), &pid, &uid,
		&gid, &fd, NULL);
	int status;
	waitpid(child, &status, 0);
	CHECK(length == 5 && strcmp(buffer, "PING") == 0, "message %zd", length);
	CHECK(pid == child, "credentials pid %d, want the child's %d", (int)pid,
		(int)child);
	CHECK(uid == getuid() && gid == getgid(), "credentials uid %d gid %d, "
		"getuid() %d getgid() %d", (int)uid, (int)gid, (int)getuid(),
		(int)getgid());
	close(pair[0]);
	printf("seqpacket\n");
}


static void
test_off(void)
{
	int pair[2];
	CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) == 0, "socketpair");
	CHECK(send(pair[1], "x", 1, 0) == 1, "send");
	char buffer[4];
	pid_t pid;
	uid_t uid;
	gid_t gid;
	int fd;
	CHECK(receive(pair[0], buffer, sizeof(buffer), &pid, &uid, &gid, &fd,
		NULL) == 1 && pid == -1, "credentials without SO_PASSCRED: pid %d",
		(int)pid);
	close(pair[0]);
	close(pair[1]);
	printf("off\n");
}


static void
test_rights(void)
{
	int pair[2], pipeFds[2];
	CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) == 0, "socketpair");
	CHECK(pipe(pipeFds) == 0, "pipe");
	enable(pair[0]);

	union {
		char space[CMSG_SPACE(sizeof(int))];
		struct cmsghdr align;
	} control;
	memset(&control, 0, sizeof(control));
	struct iovec vector = { (void*)"fd", 2 };
	struct msghdr message;
	memset(&message, 0, sizeof(message));
	message.msg_iov = &vector;
	message.msg_iovlen = 1;
	message.msg_control = control.space;
	message.msg_controllen = sizeof(control.space);
	struct cmsghdr* header = CMSG_FIRSTHDR(&message);
	header->cmsg_level = SOL_SOCKET;
	header->cmsg_type = SCM_RIGHTS;
	header->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(header), &pipeFds[1], sizeof(int));
	CHECK(sendmsg(pair[1], &message, 0) == 2, "sendmsg");
	close(pipeFds[1]);

	char buffer[4];
	pid_t pid;
	uid_t uid;
	gid_t gid;
	int fd, first;
	CHECK(receive(pair[0], buffer, sizeof(buffer), &pid, &uid, &gid, &fd,
		&first) == 2, "recvmsg");
	CHECK(pid == getpid(), "credentials pid %d, want %d", (int)pid,
		(int)getpid());
	CHECK(first, "SCM_CREDENTIALS not the first control message");
	CHECK(fd >= 0 && write(fd, "z", 1) == 1, "descriptor %d", fd);
	char got = 0;
	CHECK(read(pipeFds[0], &got, 1) == 1 && got == 'z', "pipe read");
	close(fd);
	close(pipeFds[0]);
	close(pair[0]);
	close(pair[1]);
	printf("rights\n");
}


static void
test_stream(void)
{
	char path[64];
	snprintf(path, sizeof(path), "/tmp/renguin-passcred-%d", (int)getpid());
	unlink(path);
	struct sockaddr_un address;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	strcpy(address.sun_path, path);

	int listener = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(listener >= 0, "socket");
	enable(listener);
	CHECK(bind(listener, (struct sockaddr*)&address, sizeof(address)) == 0,
		"bind %s", path);
	CHECK(listen(listener, 1) == 0, "listen");
	int client = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(client >= 0, "socket");
	CHECK(connect(client, (struct sockaddr*)&address, sizeof(address)) == 0,
		"connect");
	int accepted = accept(listener, NULL, NULL);
	CHECK(accepted >= 0, "accept");
	int value = 0;
	socklen_t length = sizeof(value);
	CHECK(getsockopt(accepted, SOL_SOCKET, SO_PASSCRED, &value, &length) == 0
		&& value == 1, "accepted socket's SO_PASSCRED %d", value);
	CHECK(write(client, "hello", 5) == 5, "write");
	char buffer[8];
	pid_t pid;
	uid_t uid;
	gid_t gid;
	int fd;
	CHECK(receive(accepted, buffer, sizeof(buffer), &pid, &uid, &gid, &fd,
		NULL) == 5, "recvmsg");
	CHECK(pid == getpid(), "credentials pid %d, want %d", (int)pid,
		(int)getpid());
	close(client);
	close(accepted);
	close(listener);
	unlink(path);
	printf("stream\n");
}


static void
test_dgram(void)
{
	int pair[2];
	CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0, "socketpair");
	enable(pair[0]);
	CHECK(send(pair[1], "d", 1, 0) == 1, "send");
	char buffer[4];
	pid_t pid;
	uid_t uid;
	gid_t gid;
	int fd;
	CHECK(receive(pair[0], buffer, sizeof(buffer), &pid, &uid, &gid, &fd,
		NULL) == 1 && pid == getpid(), "credentials pid %d, want %d",
		(int)pid, (int)getpid());
	close(pair[0]);
	close(pair[1]);
	printf("dgram\n");
}


static void
test_peercred(void)
{
	int pair[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "socketpair");
	struct ucred credentials;
	socklen_t length = sizeof(credentials);
	CHECK(getsockopt(pair[0], SOL_SOCKET, SO_PEERCRED, &credentials,
		&length) == 0, "SO_PEERCRED");
	CHECK(credentials.pid == getpid() && credentials.uid == getuid()
		&& credentials.gid == getgid(), "SO_PEERCRED pid %d uid %d gid %d, "
		"want %d %d %d", (int)credentials.pid, (int)credentials.uid,
		(int)credentials.gid, (int)getpid(), (int)getuid(), (int)getgid());
	close(pair[0]);
	close(pair[1]);
	printf("peercred\n");
}


static ssize_t
send_credentials(int fd, pid_t pid, uid_t uid, gid_t gid)
{
	union {
		char space[CMSG_SPACE(sizeof(struct ucred))];
		struct cmsghdr align;
	} control;
	memset(&control, 0, sizeof(control));
	struct iovec vector = { (void*)"cred", 4 };
	struct msghdr message;
	memset(&message, 0, sizeof(message));
	message.msg_iov = &vector;
	message.msg_iovlen = 1;
	message.msg_control = control.space;
	message.msg_controllen = sizeof(control.space);
	struct cmsghdr* header = CMSG_FIRSTHDR(&message);
	header->cmsg_level = SOL_SOCKET;
	header->cmsg_type = SCM_CREDENTIALS;
	header->cmsg_len = CMSG_LEN(sizeof(struct ucred));
	struct ucred credentials = { pid, uid, gid };
	memcpy(CMSG_DATA(header), &credentials, sizeof(credentials));
	return sendmsg(fd, &message, 0);
}


static void
test_explicit(void)
{
	int pair[2];
	CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) == 0, "socketpair");
	enable(pair[0]);
	CHECK(send_credentials(pair[1], getpid(), getuid(), getgid()) == 4,
		"sendmsg with its own credentials");
	char buffer[8];
	pid_t pid;
	uid_t uid;
	gid_t gid;
	int fd;
	CHECK(receive(pair[0], buffer, sizeof(buffer), &pid, &uid, &gid, &fd,
		NULL) == 4 && pid == getpid() && uid == getuid() && gid == getgid(),
		"received pid %d uid %d gid %d", (int)pid, (int)uid, (int)gid);
	if (geteuid() != 0) {
		errno = 0;
		CHECK(send_credentials(pair[1], getpid() + 1, getuid(), getgid())
			== -1 && errno == EPERM, "a forged pid was sent");
		errno = 0;
		CHECK(send_credentials(pair[1], getpid(), getuid() + 1, getgid())
			== -1 && errno == EPERM, "a forged uid was sent");
	}
	close(pair[0]);
	close(pair[1]);
	printf("explicit\n");
}


static void
test_ctrunc(void)
{
	int pair[2];
	CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) == 0, "socketpair");
	enable(pair[0]);
	CHECK(send(pair[1], "short", 5, 0) == 5, "send");
	union {
		char space[sizeof(struct cmsghdr)];
		struct cmsghdr align;
	} control;
	char buffer[8];
	struct iovec vector = { buffer, sizeof(buffer) };
	struct msghdr message;
	memset(&message, 0, sizeof(message));
	message.msg_iov = &vector;
	message.msg_iovlen = 1;
	message.msg_control = control.space;
	message.msg_controllen = sizeof(control.space);
	ssize_t length = recvmsg(pair[0], &message, 0);
	CHECK(length == 5 && memcmp(buffer, "short", 5) == 0, "data %zd",
		length);
	CHECK((message.msg_flags & MSG_CTRUNC) != 0, "no MSG_CTRUNC (flags "
		"0x%x, control length %zu)", message.msg_flags,
		(size_t)message.msg_controllen);
	close(pair[0]);
	close(pair[1]);
	printf("ctrunc\n");
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	test_option();
	test_seqpacket();
	test_off();
	test_rights();
	test_stream();
	test_dgram();
	test_peercred();
	test_explicit();
	test_ctrunc();
	printf("ok\n");
	return 0;
}

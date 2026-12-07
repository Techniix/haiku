/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * i386 sockets (batch 18, roadmap R13b PR 3), without libc: the
 * socketcall multiplexer, the direct socket calls, and the i386 struct
 * msghdr and cmsghdr. One line per check, then "ok".
 *
 *  socketcall  socketpair, sendto, recvfrom, shutdown and getsockopt
 *              through socketcall (102) with its 32-bit argument array;
 *              an unknown sub-call is EINVAL
 *  msghdr      sendmsg and recvmsg (direct and through socketcall) with
 *              the 28-byte i386 msghdr, two iovecs and MSG_TRUNC
 *  rights      SCM_RIGHTS passes a descriptor in a 12-byte i386 cmsghdr;
 *              the received header has the i386 length (16)
 *  ctrunc      a control buffer too small for the descriptor: MSG_CTRUNC
 *  names       bind, getsockname and connect on an AF_UNIX socket
 *              through socketcall; accept4 gets the peer's name
 *  timeout     SO_RCVTIMEO set and read back as an i386 timeval
 *  ctrl_huge   (review of #131, finding 1) recvmsg of 8 descriptors with
 *              msg_controllen 0xffffffff and 0xfffffff0, 1000 rounds each:
 *              the converted message arrives whole (the old kernel
 *              allocated capacity + 1 in 32 bits, 0 bytes, and wrote the
 *              messages past the object: a slab panic)
 *  mmsg_race   recvmmsg while another thread keeps changing the
 *              mmsghdrs' msg_controllen between 64 and 0xffffffff: the
 *              kernel uses the value it read before the call (it read it
 *              again afterwards)
 *  mmsg_partial recvmmsg of two messages whose second mmsghdr lies on a
 *              read-only page: the count so far (1), as Linux
 */

#include "sys32.h"

#define AF_UNIX			1
#define SOCK_STREAM		1
#define SOCK_DGRAM		2
#define SOL_SOCKET		1
#define SO_TYPE			3
#define SO_RCVTIMEO		20
#define SCM_RIGHTS		1
#define MSG_TRUNC		0x20
#define MSG_CTRUNC		0x08

#define SYS_SOCKET		1
#define SYS_BIND		2
#define SYS_CONNECT		3
#define SYS_LISTEN		4
#define SYS_GETSOCKNAME	6
#define SYS_SOCKETPAIR	8
#define SYS_SENDTO		11
#define SYS_RECVFROM	12
#define SYS_SHUTDOWN	13
#define SYS_SETSOCKOPT	14
#define SYS_GETSOCKOPT	15
#define SYS_SENDMSG		16
#define SYS_RECVMSG		17
#define SYS_ACCEPT4		18

struct msghdr32 {
	u32		name;
	u32		namelen;
	u32		iov;
	u32		iovlen;
	u32		control;
	u32		controllen;
	u32		flags;
};

struct cmsghdr32 {
	u32		len;
	int		level;
	int		type;
};

struct sockaddr_un32 {
	u16		family;
	char	path[108];
};

static long
socketcall(int op, u32 a, u32 b, u32 c, u32 d, u32 e, u32 f)
{
	u32 args[6] = { a, b, c, d, e, f };
	return call2(NR_socketcall, op, args);
}

static int
socketcall_check(void)
{
	int pair[2] = { -1, -1 };
	if (socketcall(SYS_SOCKETPAIR, AF_UNIX, SOCK_DGRAM, 0, (u32)pair, 0, 0)
			!= 0 || pair[0] < 0 || pair[1] < 0)
		return 1;
	if (socketcall(SYS_SENDTO, pair[0], (u32)"dgram", 5, 0, 0, 0) != 5)
		return 2;
	char buffer[16] = { 0 };
	if (socketcall(SYS_RECVFROM, pair[1], (u32)buffer, sizeof(buffer), 0,
			0, 0) != 5 || !same(buffer, "dgram"))
		return 3;
	int type = 0;
	u32 size = sizeof(type);
	if (socketcall(SYS_GETSOCKOPT, pair[0], SOL_SOCKET, SO_TYPE, (u32)&type,
			(u32)&size, 0) != 0 || type != SOCK_DGRAM || size != 4)
		return 4;
	if (socketcall(SYS_SHUTDOWN, pair[0], 2, 0, 0, 0, 0) != 0)
		return 5;
	if (socketcall(99, 0, 0, 0, 0, 0, 0) != -22)
		return 6;
	/* the argument array itself unreadable: EFAULT */
	if (call2(NR_socketcall, SYS_SOCKET, 8) != -14)
		return 7;
	call1(NR_close, pair[0]);
	call1(NR_close, pair[1]);
	return 0;
}

static int
msghdr_round(int pair[2], int direct)
{
	struct iovec32 out[2] = { { (u32)"hello ", 6 }, { (u32)"world", 5 } };
	struct msghdr32 message = { 0, 0, (u32)out, 2, 0, 0, 0 };
	long sent = direct ? call3(NR_sendmsg, pair[0], &message, 0)
		: socketcall(SYS_SENDMSG, pair[0], (u32)&message, 0, 0, 0, 0);
	if (sent != 11)
		return 1;
	char a[4] = { 0 }, b[5] = { 0 };
	struct iovec32 in[2] = { { (u32)a, 3 }, { (u32)b, 4 } };
	struct msghdr32 received = { 0, 0, (u32)in, 2, 0, 0, 0xffff };
	long got = direct ? call3(NR_recvmsg, pair[1], &received, 0)
		: socketcall(SYS_RECVMSG, pair[1], (u32)&received, 0, 0, 0, 0);
	if (got != 7 || a[0] != 'h' || a[2] != 'l' || b[0] != 'l'
		|| b[3] != 'w' || (received.flags & MSG_TRUNC) == 0)
		return 2;
	return 0;
}

static int
msghdr_check(void)
{
	int pair[2];
	if (call4(NR_socketpair, AF_UNIX, SOCK_DGRAM, 0, pair) != 0)
		return 10;
	int result = msghdr_round(pair, 1);
	if (result == 0) {
		result = msghdr_round(pair, 0);
		if (result != 0)
			result += 20;
	}
	call1(NR_close, pair[0]);
	call1(NR_close, pair[1]);
	return result;
}

static int
rights_check(int ctrunc)
{
	int pair[2];
	if (call4(NR_socketpair, AF_UNIX, SOCK_DGRAM, 0, pair) != 0)
		return 1;
	int pipes[2];
	if (call1(NR_pipe, pipes) != 0)
		return 2;
	u32 control[4];
	struct cmsghdr32* header = (struct cmsghdr32*)control;
	header->len = sizeof(struct cmsghdr32) + sizeof(int);
	header->level = SOL_SOCKET;
	header->type = SCM_RIGHTS;
	control[3] = pipes[1];
	struct iovec32 out = { (u32)"r", 1 };
	struct msghdr32 message = { 0, 0, (u32)&out, 1, (u32)control, 16, 0 };
	if (call3(NR_sendmsg, pair[0], &message, 0) != 1)
		return 3;
	char c = 0;
	struct iovec32 in = { (u32)&c, 1 };
	u32 received[8];
	memset(received, 0xaa, sizeof(received));
	struct msghdr32 got = { 0, 0, (u32)&in, 1, (u32)received,
		ctrunc ? 8 : sizeof(received), 0 };
	if (call3(NR_recvmsg, pair[1], &got, 0) != 1 || c != 'r')
		return 4;
	if (ctrunc) {
		if ((got.flags & MSG_CTRUNC) == 0)
			return 5;
	} else {
		struct cmsghdr32* back = (struct cmsghdr32*)received;
		if (got.controllen != 16 || back->len != 16
			|| back->level != SOL_SOCKET || back->type != SCM_RIGHTS)
			return 6;
		int fd = (int)received[3];
		if (fd < 0 || fd == pipes[1])
			return 7;
		/* the passed descriptor is the pipe's write end */
		if (call3(NR_write, fd, "p", 1) != 1)
			return 8;
		char p = 0;
		if (call3(NR_read, pipes[0], &p, 1) != 1 || p != 'p')
			return 9;
		call1(NR_close, fd);
	}
	call1(NR_close, pipes[0]);
	call1(NR_close, pipes[1]);
	call1(NR_close, pair[0]);
	call1(NR_close, pair[1]);
	return 0;
}

static int
names_check(void)
{
	static const char kPath[] = "/tmp/renguin-i386-socket";
	call1(NR_unlink, kPath);
	long server = socketcall(SYS_SOCKET, AF_UNIX, SOCK_STREAM, 0, 0, 0, 0);
	if (server < 0)
		return 1;
	struct sockaddr_un32 address;
	memset(&address, 0, sizeof(address));
	address.family = AF_UNIX;
	memcpy(address.path, kPath, sizeof(kPath));
	if (socketcall(SYS_BIND, server, (u32)&address, sizeof(address), 0, 0,
			0) != 0)
		return 2;
	if (socketcall(SYS_LISTEN, server, 4, 0, 0, 0, 0) != 0)
		return 3;
	struct sockaddr_un32 name;
	memset(&name, 0, sizeof(name));
	u32 nameLength = sizeof(name);
	if (socketcall(SYS_GETSOCKNAME, server, (u32)&name, (u32)&nameLength, 0,
			0, 0) != 0 || name.family != AF_UNIX || !same(name.path, kPath))
		return 4;
	long client = socketcall(SYS_SOCKET, AF_UNIX, SOCK_STREAM, 0, 0, 0, 0);
	if (socketcall(SYS_CONNECT, client, (u32)&address, sizeof(address), 0,
			0, 0) != 0)
		return 5;
	struct sockaddr_un32 peer;
	u32 peerLength = sizeof(peer);
	long accepted = socketcall(SYS_ACCEPT4, server, (u32)&peer,
		(u32)&peerLength, 0, 0, 0);
	if (accepted < 0 || peer.family != AF_UNIX)
		return 6;
	if (call3(NR_write, client, "s", 1) != 1)
		return 7;
	char c = 0;
	if (call3(NR_read, accepted, &c, 1) != 1 || c != 's')
		return 8;
	call1(NR_close, accepted);
	call1(NR_close, client);
	call1(NR_close, server);
	call1(NR_unlink, kPath);
	return 0;
}

static int
timeout_check(void)
{
	int pair[2];
	if (call4(NR_socketpair, AF_UNIX, SOCK_DGRAM, 0, pair) != 0)
		return 1;
	struct timeval32 timeout = { 2, 500000 };
	if (socketcall(SYS_SETSOCKOPT, pair[0], SOL_SOCKET, SO_RCVTIMEO,
			(u32)&timeout, sizeof(timeout), 0) != 0)
		return 2;
	struct timeval32 back = { 0, 0 };
	u32 size = sizeof(back);
	if (socketcall(SYS_GETSOCKOPT, pair[0], SOL_SOCKET, SO_RCVTIMEO,
			(u32)&back, (u32)&size, 0) != 0 || size != 8 || back.tv_sec != 2
		|| back.tv_usec < 490000 || back.tv_usec > 510000)
		return 3;
	/* a short receive timeout ends a blocking recvfrom with EAGAIN */
	struct timeval32 brief = { 0, 50000 };
	socketcall(SYS_SETSOCKOPT, pair[0], SOL_SOCKET, SO_RCVTIMEO,
		(u32)&brief, sizeof(brief), 0);
	char c;
	if (socketcall(SYS_RECVFROM, pair[0], (u32)&c, 1, 0, 0, 0) != -11)
		return 4;
	call1(NR_close, pair[0]);
	call1(NR_close, pair[1]);
	return 0;
}

#define NR_mprotect		125
#define NR_clone		120
#define NR_sched_yield	158
#define NR_recvmmsg		337
#define NR_sendto		369
#define MSG_DONTWAIT	0x40
#define NFDS			8

struct mmsghdr32 {
	struct msghdr32	hdr;
	u32				len;
};

/* one datagram carrying NFDS copies of a pipe's write end */
static int
send_fds(int socket, int fd)
{
	u32 control[3 + NFDS];
	struct cmsghdr32* header = (struct cmsghdr32*)control;
	header->len = sizeof(struct cmsghdr32) + NFDS * 4;
	header->level = SOL_SOCKET;
	header->type = SCM_RIGHTS;
	for (int i = 0; i < NFDS; i++)
		control[3 + i] = fd;
	struct iovec32 out = { (u32)"r", 1 };
	struct msghdr32 message = { 0, 0, (u32)&out, 1, (u32)control,
		sizeof(control), 0 };
	return call3(NR_sendmsg, socket, &message, 0) == 1 ? 0 : 1;
}

/* closes the descriptors a received control buffer of \a length bytes
   holds; returns how many */
static int
close_fds(const u32* control, u32 length)
{
	int closed = 0;
	u32 offset = 0;
	while (offset + 12 <= length) {
		const struct cmsghdr32* header
			= (const struct cmsghdr32*)((const u8*)control + offset);
		if (header->len < 12 || header->len > length - offset)
			break;
		if (header->level == SOL_SOCKET && header->type == SCM_RIGHTS) {
			for (u32 i = 12; i + 4 <= header->len; i += 4) {
				call1(NR_close, *(const u32*)((const u8*)header + i));
				closed++;
			}
		}
		offset += (header->len + 3) & ~3u;
	}
	return closed;
}

static u32 sReceived[4096];

static int
ctrl_huge_check(void)
{
	static const u32 kLengths[2] = { 0xffffffffu, 0xfffffff0u };
	for (int which = 0; which < 2; which++) {
		for (int round = 0; round < 1000; round++) {
			int pair[2];
			if (call4(NR_socketpair, AF_UNIX, SOCK_DGRAM, 0, pair) != 0)
				return 1;
			int pipes[2];
			if (call1(NR_pipe, pipes) != 0)
				return 2;
			if (send_fds(pair[0], pipes[1]) != 0)
				return 3;
			char c = 0;
			struct iovec32 in = { (u32)&c, 1 };
			struct msghdr32 got = { 0, 0, (u32)&in, 1, (u32)sReceived,
				kLengths[which], 0 };
			if (call3(NR_recvmsg, pair[1], &got, 0) != 1)
				return 4;
			struct cmsghdr32* back = (struct cmsghdr32*)sReceived;
			if (got.controllen != 12 + NFDS * 4 || back->len != 12 + NFDS * 4
				|| (got.flags & MSG_CTRUNC) != 0)
				return 5;
			if (close_fds(sReceived, got.controllen) != NFDS)
				return 6;
			call1(NR_close, pipes[0]);
			call1(NR_close, pipes[1]);
			call1(NR_close, pair[0]);
			call1(NR_close, pair[1]);
		}
	}
	return 0;
}

static struct mmsghdr32 sRace[2];
static volatile int sRaceStop;
static volatile int sRaceDone;
static u32 sRaceStack[1024] __attribute__((aligned(16)));

static void
race_body(void)
{
	while (!sRaceStop) {
		sRace[0].hdr.controllen = 0xffffffffu;
		sRace[1].hdr.controllen = 0xffffffffu;
		sRace[0].hdr.controllen = 64;
		sRace[1].hdr.controllen = 64;
	}
	sRaceDone = 1;
}

static long
clone_thread(void (*function)(void), u32* stackTop)
{
	u32* stack = stackTop;
	*--stack = (u32)function;
	long result;
	__asm__ volatile(
		"int $0x80\n\t"
		"testl %%eax, %%eax\n\t"
		"jnz 1f\n\t"
		"popl %%eax\n\t"
		"call *%%eax\n\t"
		"movl $1, %%eax\n\t"
		"xorl %%ebx, %%ebx\n\t"
		"int $0x80\n\t"
		"1:"
		: "=a"(result)
		: "a"(NR_clone), "b"(0x100 | 0x200 | 0x400 | 0x800 | 0x10000
			| 0x40000), "c"(stack), "d"(0), "S"(0), "D"(0)
		: "memory");
	return result;
}

static int
mmsg_race_check(void)
{
	static u32 controls[2][64];
	static char bytes[2];
	static struct iovec32 iovs[2];
	int pair[2];
	if (call4(NR_socketpair, AF_UNIX, SOCK_DGRAM, 0, pair) != 0)
		return 1;
	int pipes[2];
	if (call1(NR_pipe, pipes) != 0)
		return 2;
	for (int i = 0; i < 2; i++) {
		iovs[i].base = (u32)&bytes[i];
		iovs[i].len = 1;
		sRace[i].hdr.iov = (u32)&iovs[i];
		sRace[i].hdr.iovlen = 1;
		sRace[i].hdr.control = (u32)controls[i];
		sRace[i].hdr.controllen = 64;
	}
	sRaceStop = 0;
	sRaceDone = 0;
	if (clone_thread(race_body, sRaceStack + 1024) <= 0)
		return 3;
	int failed = 0;
	for (int round = 0; round < 1000 && failed == 0; round++) {
		if (send_fds(pair[0], pipes[1]) != 0
			|| send_fds(pair[0], pipes[1]) != 0) {
			failed = 4;
			break;
		}
		long count = call5(NR_recvmmsg, pair[1], sRace, 2, MSG_DONTWAIT, 0);
		if (count < 1 || count > 2) {
			failed = 5;
			break;
		}
		for (int i = 0; i < count; i++) {
			/* whatever the thread left in it: what the kernel wrote is at
			   most the 64 bytes there are */
			u32 written = sRace[i].hdr.controllen;
			if (written > 64 && written != 0xffffffffu)
				failed = 6;
			close_fds(controls[i], written > 64 ? 64 : written);
		}
		/* a message left over goes now */
		while (call5(NR_recvmmsg, pair[1], sRace, 1, MSG_DONTWAIT, 0) == 1)
			close_fds(controls[0], 64);
	}
	sRaceStop = 1;
	while (!sRaceDone)
		call0(NR_sched_yield);
	call1(NR_close, pipes[0]);
	call1(NR_close, pipes[1]);
	call1(NR_close, pair[0]);
	call1(NR_close, pair[1]);
	return failed;
}

static int
mmsg_partial_check(void)
{
	/* two pages: the array's second entry on the second, read-only one */
	u8* pages = (u8*)call6(NR_mmap2, 0, 8192, 3, 0x22, -1, 0);
	if ((long)pages < 0 && (long)pages > -4096)
		return 1;
	struct mmsghdr32* array
		= (struct mmsghdr32*)(pages + 4096 - sizeof(struct mmsghdr32));
	static char bytes[2];
	static struct iovec32 iovs[2];
	for (int i = 0; i < 2; i++) {
		iovs[i].base = (u32)&bytes[i];
		iovs[i].len = 1;
		memset(&array[i], 0, sizeof(array[i]));
		array[i].hdr.iov = (u32)&iovs[i];
		array[i].hdr.iovlen = 1;
	}
	if (call3(NR_mprotect, pages + 4096, 4096, 1) != 0)
		return 2;
	int pair[2];
	if (call4(NR_socketpair, AF_UNIX, SOCK_DGRAM, 0, pair) != 0)
		return 3;
	if (call6(NR_sendto, pair[0], "a", 1, 0, 0, 0) != 1
		|| call6(NR_sendto, pair[0], "b", 1, 0, 0, 0) != 1)
		return 4;
	long count = call5(NR_recvmmsg, pair[1], array, 2, MSG_DONTWAIT, 0);
	call1(NR_close, pair[0]);
	call1(NR_close, pair[1]);
	if (count != 1)
		return 10 + (count < 0 ? -count : count);
	if (array[0].len != 1 || bytes[0] != 'a')
		return 5;
	return 0;
}

void
start(unsigned long* stack)
{
	(void)stack;
	check("socketcall", socketcall_check());
	check("msghdr", msghdr_check());
	check("rights", rights_check(0));
	check("ctrunc", rights_check(1));
	check("names", names_check());
	check("timeout", timeout_check());
	check("ctrl_huge", ctrl_huge_check());
	check("mmsg_race", mmsg_race_check());
	check("mmsg_partial", mmsg_partial_check());
	say("ok");
	quit(0);
}

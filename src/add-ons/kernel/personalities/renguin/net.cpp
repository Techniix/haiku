/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Linux sockets on Haiku's network stack (roadmap F-27, Renguin networking).
 *
 * The socket calls map onto Haiku's own (src/system/kernel/fs/socket.cpp)
 * through their _user_* entry points, with Linux structures translated into
 * scratch space on the caller's user stack (usermem.cpp). What differs
 * between the two ABIs, and is translated here, is what FreeBSD's
 * Linuxulator translates in sys/compat/linux/linux_socket.c:
 *
 *  - socket addresses: Linux has a 16-bit sa_family and no sa_len; the
 *    address family numbers differ (AF_UNIX 1/9, AF_INET 2/1, AF_INET6
 *    10/5); Haiku's sockaddr_in is 32 bytes, Linux's 16. AF_UNIX paths are
 *    looked up in the Linux root like any other path (path.cpp), so a
 *    program inside it binds where it expects and connects to sockets
 *    outside it (Haiku's /tmp, where the Wayland socket lives) where the
 *    root has nothing at that path; returned paths have the root removed.
 *  - socket types and flags: SOCK_NONBLOCK/SOCK_CLOEXEC values, MSG_* flags.
 *  - socket options: level SOL_SOCKET is 1 (Haiku -1), and nearly every
 *    option number differs; IPPROTO_IP, IPPROTO_IPV6 and IPPROTO_TCP
 *    options are mapped by table; unknown ones fail with ENOPROTOOPT, as
 *    Linux does.
 *  - struct msghdr (Linux: size_t msg_iovlen and msg_controllen) and
 *    struct cmsghdr (Linux: size_t cmsg_len); SCM_RIGHTS descriptors are
 *    passed by Haiku's stack unchanged (descriptor numbers are the same in
 *    both worlds), so a Linux program can hand a memfd to a native Wayland
 *    compositor and back.
 *  - recvmmsg()/sendmmsg() as loops over recvmsg()/sendmsg().
 *
 * NETLINK_ROUTE, read-only. glibc's and musl's getifaddrs() and
 * if_nameindex(), "ip addr", "ip route" and many programs ask the kernel
 * for interfaces, addresses and routes over netlink. A netlink socket here
 * is the user end of a datagram socketpair whose other end the module keeps
 * (in the kernel team's descriptor table); a request sent on it is answered
 * at once by writing the reply messages into the kernel end, so the reply
 * is queued before send() returns (musl reads it with MSG_DONTWAIT), poll()
 * sees it, and the descriptor behaves like any socket otherwise (dup, fork,
 * close-on-exec, epoll). Answered: RTM_GETLINK, RTM_GETADDR and RTM_GETROUTE
 * (dumps and single requests), from Haiku's interface list (SIOCGIFCONF on
 * AF_LINK, AF_INET and AF_INET6 sockets) and routing tables (SIOCGRTTABLE).
 * Anything that would change the configuration gets EPERM; other requests
 * EOPNOTSUPP (in an NLMSG_ERROR reply, as Linux sends them).
 *
 * Interface names: Haiku names interfaces by device path ("/dev/net/
 * ipro1000/0") or "loop"; Linux names are at most 15 characters and
 * programs expect "lo". Linux programs see the loopback interface as "lo"
 * and the others as "eth0", "eth1", ... in Haiku's
 * index order (Wi-Fi too: Haiku's link layer reports both as Ethernet);
 * the interface indexes are Haiku's. The SIOCGIF* ioctls take
 * and return these names.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <KernelExport.h>

#include <AutoDeleter.h>

#include <net/if.h>
#include <net/if_dl.h>
#include <net/if_types.h>
#include <net/route.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#include <sys/un.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>

#include <ByteOrder.h>

#include <fs/fd.h>
#include <lock.h>
#include <util/AutoLock.h>
#include <syscalls.h>
#include <team.h>
#include <thread.h>
#include <vfs.h>
#include <util/iovec_support.h>
#include <unix_credentials.h>


//#define TRACE_RENGUIN_NET
#ifdef TRACE_RENGUIN_NET
#	define TRACE(x...) dprintf("renguin net: " x)
#else
#	define TRACE(x...) ;
#endif


// Linux errno values used here (asm-generic/errno.h).
#define LX_ENOTSOCK			88
#define LX_EDESTADDRREQ		89
#define LX_EMSGSIZE			90
#define LX_ENOPROTOOPT		92
#define LX_EPROTONOSUPPORT	93
#define LX_ESOCKTNOSUPPORT	94
#define LX_EAFNOSUPPORT		97
#define LX_EADDRNOTAVAIL	99
#define LX_ENETUNREACH		101
#define LX_ENOBUFS			105
#define LX_ENOTCONN			107
#define LX_ECONNREFUSED		111
#define LX_ENODEV			19

// Address families (linux/socket.h).
#define LX_AF_UNSPEC		0
#define LX_AF_UNIX			1
#define LX_AF_INET			2
#define LX_AF_INET6			10
#define LX_AF_NETLINK		16
#define LX_AF_PACKET		17

// Socket types and creation flags.
#define LX_SOCK_TYPE_MASK	0xf
#define LX_SOCK_NONBLOCK	00004000
#define LX_SOCK_CLOEXEC		02000000

// Message flags.
#define LX_MSG_OOB			0x1
#define LX_MSG_PEEK			0x2
#define LX_MSG_DONTROUTE	0x4
#define LX_MSG_CTRUNC		0x8
#define LX_MSG_TRUNC		0x20
#define LX_MSG_DONTWAIT		0x40
#define LX_MSG_EOR			0x80
#define LX_MSG_WAITALL		0x100
#define LX_MSG_ERRQUEUE		0x2000
#define LX_MSG_NOSIGNAL		0x4000
#define LX_MSG_MORE			0x8000
#define LX_MSG_WAITFORONE	0x10000
#define LX_MSG_CMSG_CLOEXEC	0x40000000
#define LX_MSG_CMSG_COMPAT	0x80000000

// Levels and options.
#define LX_SOL_SOCKET		1
#define LX_SOL_IP			0
#define LX_SOL_TCP			6
#define LX_SOL_UDP			17
#define LX_SOL_IPV6			41

#define LX_SO_DEBUG			1
#define LX_SO_REUSEADDR		2
#define LX_SO_TYPE			3
#define LX_SO_ERROR			4
#define LX_SO_DONTROUTE		5
#define LX_SO_BROADCAST		6
#define LX_SO_SNDBUF		7
#define LX_SO_RCVBUF		8
#define LX_SO_KEEPALIVE		9
#define LX_SO_OOBINLINE		10
#define LX_SO_NO_CHECK		11
#define LX_SO_PRIORITY		12
#define LX_SO_LINGER		13
#define LX_SO_REUSEPORT		15
#define LX_SO_PASSCRED		16
#define LX_SO_PEERCRED		17
#define LX_SO_RCVLOWAT		18
#define LX_SO_SNDLOWAT		19
#define LX_SO_RCVTIMEO		20
#define LX_SO_SNDTIMEO		21
#define LX_SO_BINDTODEVICE	25
#define LX_SO_TIMESTAMP		29
#define LX_SO_ACCEPTCONN	30
#define LX_SO_SNDBUFFORCE	32
#define LX_SO_RCVBUFFORCE	33
#define LX_SO_PASSSEC		34
#define LX_SO_MARK			36
#define LX_SO_PROTOCOL		38
#define LX_SO_DOMAIN		39
#define LX_SO_RXQ_OVFL		40
#define LX_SO_BUSY_POLL		46
#define LX_SO_INCOMING_CPU	49

#define LX_SCM_RIGHTS		1
#define LX_SCM_CREDENTIALS	2

// struct ucred (SCM_CREDENTIALS, SO_PEERCRED): the layout of Haiku's
struct linux_ucred {
	int32	pid;
	uint32	uid;
	uint32	gid;
};

#define LX_IP_TOS				1
#define LX_IP_TTL				2
#define LX_IP_HDRINCL			3
#define LX_IP_OPTIONS			4
#define LX_IP_RECVOPTS			6
#define LX_IP_RETOPTS			7
#define LX_IP_PKTINFO			8
#define LX_IP_MTU_DISCOVER		10
#define LX_IP_RECVERR			11
#define LX_IP_RECVTTL			12
#define LX_IP_RECVTOS			13
#define LX_IP_FREEBIND			15
#define LX_IP_MULTICAST_IF		32
#define LX_IP_MULTICAST_TTL		33
#define LX_IP_MULTICAST_LOOP	34
#define LX_IP_ADD_MEMBERSHIP	35
#define LX_IP_DROP_MEMBERSHIP	36

#define LX_IPV6_UNICAST_HOPS	16
#define LX_IPV6_MULTICAST_IF	17
#define LX_IPV6_MULTICAST_HOPS	18
#define LX_IPV6_MULTICAST_LOOP	19
#define LX_IPV6_JOIN_GROUP		20
#define LX_IPV6_LEAVE_GROUP		21
#define LX_IPV6_MTU_DISCOVER	23
#define LX_IPV6_RECVERR			25
#define LX_IPV6_V6ONLY			26
#define LX_IPV6_RECVPKTINFO		49
#define LX_IPV6_PKTINFO			50
#define LX_IPV6_RECVHOPLIMIT	51
#define LX_IPV6_HOPLIMIT		52
#define LX_IPV6_DONTFRAG		62
#define LX_IPV6_RECVTCLASS		66
#define LX_IPV6_TCLASS			67

#define LX_TCP_NODELAY			1
#define LX_TCP_MAXSEG			2
#define LX_TCP_CORK				3
#define LX_TCP_KEEPIDLE			4
#define LX_TCP_KEEPINTVL		5
#define LX_TCP_KEEPCNT			6
#define LX_TCP_SYNCNT			7
#define LX_TCP_LINGER2			8
#define LX_TCP_DEFER_ACCEPT		9
#define LX_TCP_WINDOW_CLAMP		10
#define LX_TCP_INFO				11
#define LX_TCP_QUICKACK			12
#define LX_TCP_CONGESTION		13
#define LX_TCP_USER_TIMEOUT		18
#define LX_TCP_FASTOPEN			23
#define LX_TCP_FASTOPEN_CONNECT	30

// Socket ioctls (linux/sockios.h).
#define LX_SIOCGIFNAME		0x8910
#define LX_SIOCGIFCONF		0x8912
#define LX_SIOCGIFFLAGS		0x8913
#define LX_SIOCGIFADDR		0x8915
#define LX_SIOCGIFDSTADDR	0x8917
#define LX_SIOCGIFBRDADDR	0x8919
#define LX_SIOCGIFNETMASK	0x891b
#define LX_SIOCGIFMETRIC	0x891d
#define LX_SIOCGIFMTU		0x8921
#define LX_SIOCGIFHWADDR	0x8927
#define LX_SIOCGIFINDEX		0x8933
#define LX_SIOCGIFTXQLEN	0x8942
#define LX_SIOCATMARK		0x8905
#define LX_SIOCGSTAMP		0x8906

// Interface flags (linux/if.h).
#define LX_IFF_UP			0x1
#define LX_IFF_BROADCAST	0x2
#define LX_IFF_DEBUG		0x4
#define LX_IFF_LOOPBACK		0x8
#define LX_IFF_POINTOPOINT	0x10
#define LX_IFF_RUNNING		0x40
#define LX_IFF_NOARP		0x80
#define LX_IFF_PROMISC		0x100
#define LX_IFF_ALLMULTI		0x200
#define LX_IFF_MULTICAST	0x1000
#define LX_IFF_LOWER_UP		0x10000

#define LX_ARPHRD_ETHER		1
#define LX_ARPHRD_IEEE80211	801
#define LX_ARPHRD_LOOPBACK	772
#define LX_ARPHRD_NONE		0xfffe

#define LX_IFNAMSIZ			16


struct linux_sockaddr {
	uint16	sa_family;
	char	sa_data[14];
};

struct linux_sockaddr_in {
	uint16	sin_family;
	uint16	sin_port;
	uint32	sin_addr;
	uint8	sin_zero[8];
};

struct linux_sockaddr_in6 {
	uint16	sin6_family;
	uint16	sin6_port;
	uint32	sin6_flowinfo;
	uint8	sin6_addr[16];
	uint32	sin6_scope_id;
};

#define LX_UNIX_PATH_MAX	108
struct linux_sockaddr_un {
	uint16	sun_family;
	char	sun_path[LX_UNIX_PATH_MAX];
};

struct linux_sockaddr_nl {
	uint16	nl_family;
	uint16	nl_pad;
	uint32	nl_pid;
	uint32	nl_groups;
};

struct linux_msghdr {
	uint64	msg_name;
	uint32	msg_namelen;
	uint32	pad1;
	uint64	msg_iov;
	uint64	msg_iovlen;
	uint64	msg_control;
	uint64	msg_controllen;
	uint32	msg_flags;
	uint32	pad2;
};

struct linux_mmsghdr {
	linux_msghdr	msg_hdr;
	uint32			msg_len;
	uint32			pad;
};

struct linux_cmsghdr {
	uint64	cmsg_len;
	int32	cmsg_level;
	int32	cmsg_type;
};

#define LX_CMSG_ALIGN(length)	(((length) + 7) & ~(size_t)7)
#define LX_CMSG_HDRLEN			sizeof(linux_cmsghdr)

struct linux_ifreq {
	char	ifr_name[LX_IFNAMSIZ];
	union {
		linux_sockaddr	addr;
		int32			value;
		uint64			pointer;
		uint8			pad[24];
	};
};

struct linux_ifconf {
	int32	ifc_len;
	int32	pad;
	uint64	ifc_buf;
};

// Netlink (linux/netlink.h, linux/rtnetlink.h, linux/if_link.h,
// linux/if_addr.h).
#define LX_NETLINK_ROUTE	0
#define LX_NETLINK_KOBJECT_UEVENT	15
#define LX_SOL_NETLINK		270
#define LX_NETLINK_ADD_MEMBERSHIP	1
#define LX_NETLINK_DROP_MEMBERSHIP	2

struct linux_nlmsghdr {
	uint32	nlmsg_len;
	uint16	nlmsg_type;
	uint16	nlmsg_flags;
	uint32	nlmsg_seq;
	uint32	nlmsg_pid;
};

#define LX_NLMSG_ALIGN(length)	(((length) + 3) & ~(size_t)3)
#define LX_NLMSG_HDRLEN			LX_NLMSG_ALIGN(sizeof(linux_nlmsghdr))

#define LX_NLMSG_NOOP		1
#define LX_NLMSG_ERROR		2
#define LX_NLMSG_DONE		3

#define LX_NLM_F_REQUEST	0x1
#define LX_NLM_F_MULTI		0x2
#define LX_NLM_F_ACK		0x4
#define LX_NLM_F_ROOT		0x100
#define LX_NLM_F_MATCH		0x200
#define LX_NLM_F_DUMP		(LX_NLM_F_ROOT | LX_NLM_F_MATCH)

#define LX_RTM_NEWLINK		16
#define LX_RTM_GETLINK		18
#define LX_RTM_NEWADDR		20
#define LX_RTM_GETADDR		22
#define LX_RTM_NEWROUTE		24
#define LX_RTM_GETROUTE		26
#define LX_RTM_NEWNEIGH		28
#define LX_RTM_GETNEIGH		30
#define LX_RTM_NEWRULE		32
#define LX_RTM_GETRULE		34

struct linux_ifinfomsg {
	uint8	ifi_family;
	uint8	pad;
	uint16	ifi_type;
	int32	ifi_index;
	uint32	ifi_flags;
	uint32	ifi_change;
};

struct linux_ifaddrmsg {
	uint8	ifa_family;
	uint8	ifa_prefixlen;
	uint8	ifa_flags;
	uint8	ifa_scope;
	uint32	ifa_index;
};

struct linux_rtmsg {
	uint8	rtm_family;
	uint8	rtm_dst_len;
	uint8	rtm_src_len;
	uint8	rtm_tos;
	uint8	rtm_table;
	uint8	rtm_protocol;
	uint8	rtm_scope;
	uint8	rtm_type;
	uint32	rtm_flags;
};

struct linux_rtattr {
	uint16	rta_len;
	uint16	rta_type;
};

#define LX_RTA_ALIGN(length)	(((length) + 3) & ~(size_t)3)

#define LX_IFLA_ADDRESS		1
#define LX_IFLA_BROADCAST	2
#define LX_IFLA_IFNAME		3
#define LX_IFLA_MTU			4
#define LX_IFLA_TXQLEN		13
#define LX_IFLA_OPERSTATE	16

#define LX_IFA_ADDRESS		1
#define LX_IFA_LOCAL		2
#define LX_IFA_LABEL		3
#define LX_IFA_BROADCAST	4
#define LX_IFA_CACHEINFO	6
#define LX_IFA_FLAGS		8

#define LX_IFA_F_PERMANENT	0x80

#define LX_RTA_DST			1
#define LX_RTA_OIF			4
#define LX_RTA_GATEWAY		5
#define LX_RTA_PRIORITY		6
#define LX_RTA_PREFSRC		7
#define LX_RTA_TABLE		15

#define LX_RT_TABLE_MAIN	254
#define LX_RTPROT_KERNEL	2
#define LX_RTPROT_BOOT		3
#define LX_RT_SCOPE_UNIVERSE	0
#define LX_RT_SCOPE_HOST	254
#define LX_RT_SCOPE_LINK	253
#define LX_RTN_UNICAST		1
#define LX_RTN_LOCAL		2

#define LX_IF_OPER_UNKNOWN	0
#define LX_IF_OPER_DOWN		2
#define LX_IF_OPER_UP		6


// The kernel's own socket calls (socket.cpp: socket(), send() and
// socketpair() work on the kernel team's descriptors) report errors through
// errno; these return a status as the rest of this file expects.

static int
kernel_socket(int family, int type, int protocol)
{
	int fd = ::socket(family, type, protocol);
	return fd < 0 ? (errno < 0 ? errno : B_ERROR) : fd;
}


static ssize_t
kernel_send(int fd, const void* data, size_t length)
{
	ssize_t sent = ::send(fd, data, length, MSG_DONTWAIT);
	return sent < 0 ? (errno < 0 ? errno : B_ERROR) : sent;
}


static status_t
kernel_socketpair(int family, int type, int fds[2])
{
	if (::socketpair(family, type, 0, fds) < 0)
		return errno < 0 ? errno : B_ERROR;
	return B_OK;
}


// #pragma mark - addresses


static int
family_to_haiku(int family)
{
	switch (family) {
		case LX_AF_UNSPEC:	return AF_UNSPEC;
		case LX_AF_UNIX:	return AF_UNIX;
		case LX_AF_INET:	return AF_INET;
		case LX_AF_INET6:	return AF_INET6;
		default:			return -1;
	}
}


static int
family_from_haiku(int family)
{
	switch (family) {
		case AF_UNSPEC:	return LX_AF_UNSPEC;
		case AF_UNIX:	return LX_AF_UNIX;
		case AF_INET:	return LX_AF_INET;
		case AF_INET6:	return LX_AF_INET6;
		default:		return family;
	}
}


/*!	Reads a Linux socket address from \a userAddress and builds the Haiku
	one in \a address. AF_UNIX paths are translated into the Linux root:
	\a create allows the last component not to exist yet (bind()).
	Returns 0 or a negative Linux errno.
*/
static int64
address_from_linux_plain(uint64 userAddress, uint32 length,
	sockaddr_storage* address, socklen_t* _length, bool create)
{
	memset(address, 0, sizeof(*address));
	if (length < sizeof(uint16) || length > 128)
		return -LX_EINVAL;

	uint8 buffer[128];
	if (renguin_copy_in(buffer, userAddress, length) != B_OK)
		return -LX_EFAULT;
	uint16 family = *(uint16*)buffer;

	switch (family) {
		case LX_AF_UNSPEC:
			address->ss_family = AF_UNSPEC;
			address->ss_len = sizeof(sockaddr);
			*_length = sizeof(sockaddr);
			return 0;

		case LX_AF_INET:
		{
			if (length < sizeof(linux_sockaddr_in))
				return -LX_EINVAL;
			linux_sockaddr_in* in = (linux_sockaddr_in*)buffer;
			sockaddr_in* out = (sockaddr_in*)address;
			out->sin_len = sizeof(sockaddr_in);
			out->sin_family = AF_INET;
			out->sin_port = in->sin_port;
			out->sin_addr.s_addr = in->sin_addr;
			*_length = sizeof(sockaddr_in);
			return 0;
		}

		case LX_AF_INET6:
		{
			if (length < offsetof(linux_sockaddr_in6, sin6_scope_id))
				return -LX_EINVAL;
			linux_sockaddr_in6* in6 = (linux_sockaddr_in6*)buffer;
			sockaddr_in6* out = (sockaddr_in6*)address;
			out->sin6_len = sizeof(sockaddr_in6);
			out->sin6_family = AF_INET6;
			out->sin6_port = in6->sin6_port;
			out->sin6_flowinfo = in6->sin6_flowinfo;
			memcpy(&out->sin6_addr, in6->sin6_addr, 16);
			out->sin6_scope_id = length >= sizeof(linux_sockaddr_in6)
				? in6->sin6_scope_id : 0;
			*_length = sizeof(sockaddr_in6);
			return 0;
		}

		case LX_AF_UNIX:
		{
			sockaddr_un* out = (sockaddr_un*)address;
			out->sun_family = AF_UNIX;
			size_t pathLength = length - offsetof(linux_sockaddr_un, sun_path);
			if (pathLength == 0) {
				// autobind / unnamed: Haiku's empty address (bind() picks
				// an internal name, connect() refuses it as Linux does)
				out->sun_len = sizeof(sockaddr);
				*_length = out->sun_len;
				return 0;
			}
			const char* path = (const char*)buffer
				+ offsetof(linux_sockaddr_un, sun_path);
			if (path[0] == '\0') {
				// An abstract name: the bytes after the null byte up to the
				// address length, nulls included, untranslated. Renga's
				// stack keeps them apart from path names (UnixAddress.h);
				// "\0" plus 5 hex digits is the autobind form both use.
				if (pathLength > LX_UNIX_PATH_MAX)
					return -LX_EINVAL;
				if (pathLength == 1) {
					// a bare null byte: no name
					out->sun_len = sizeof(sockaddr);
					*_length = out->sun_len;
					return 0;
				}
				memcpy(out->sun_path, path, pathLength);
				out->sun_len = offsetof(sockaddr_un, sun_path) + pathLength;
				*_length = out->sun_len;
				return 0;
			}
			char* linuxPath = (char*)malloc(B_PATH_NAME_LENGTH);
			if (linuxPath == NULL)
				return -LX_ENOMEM;
			MemoryDeleter pathDeleter(linuxPath);
			size_t copied = strnlen(path, pathLength);
			memcpy(linuxPath, path, copied);
			linuxPath[copied] = '\0';
			// R3a: inside a mount namespace the path stays the Linux one:
			// the AF_UNIX protocol hands it back to Renguin's walk
			// (renguin_socket_node()), which resolves it by vnode
			status_t status = B_OK;
			if (!renguin_ns_active()) {
				status = renguin_translate_path(linuxPath, B_PATH_NAME_LENGTH,
					create ? RENGUIN_PATH_MAY_CREATE : 0);
			}
			if (status != B_OK && status != RENGUIN_STATUS_IN_PROC)
				return renguin_encode(status);
			size_t translated = strlen(linuxPath);
			if (translated >= sizeof(out->sun_path))
				return -LX_ENAMETOOLONG;
			memcpy(out->sun_path, linuxPath, translated + 1);
			out->sun_len = offsetof(sockaddr_un, sun_path) + translated + 1;
			*_length = out->sun_len;
			return 0;
		}

		case LX_AF_NETLINK:
		case LX_AF_PACKET:
		default:
			return -LX_EAFNOSUPPORT;
	}
}


// #pragma mark - network namespaces (R4 PR B)


/*!	R4 PR B (security model section 4.4): an abstract AF_UNIX name of a
	team in a network namespace other than the first carries the
	namespace's tag after its null byte, so that abstract names are the
	namespace's own, as on Linux. Haiku's autobind names ("\0" and five hex
	digits) are left alone: the stack makes them, and they are random.
*/
static const size_t kAbstractTagLength = 12;	// "\x01rn" + 8 hex + ":"

static void
abstract_tag(char* tag)
{
	char text[16];
	snprintf(text, sizeof(text), "\x01rn%08" B_PRIx32 ":",
		renguin_netns_inode());
	memcpy(tag, text, kAbstractTagLength);
}


static bool
is_autobind_name(const char* name, size_t length)
{
	if (length != 6 || name[0] != '\0')
		return false;
	for (size_t i = 1; i < 6; i++) {
		if (!isxdigit((uint8)name[i]))
			return false;
	}
	return true;
}


static bool
is_loopback(const sockaddr_storage& address)
{
	if (address.ss_family == AF_INET) {
		uint32 host = B_BENDIAN_TO_HOST_INT32(
			((const sockaddr_in&)address).sin_addr.s_addr);
		return (host >> 24) == 127;
	}
	const uint8* bytes = ((const sockaddr_in6&)address).sin6_addr.s6_addr;
	static const uint8 kLoopback[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
		0, 0, 0, 1 };
	if (memcmp(bytes, kLoopback, 16) == 0)
		return true;
	// IPv4-mapped 127.x.y.z
	static const uint8 kMapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff,
		0xff };
	return memcmp(bytes, kMapped, 12) == 0 && bytes[12] == 127;
}


static bool
is_unspecified(const sockaddr_storage& address)
{
	if (address.ss_family == AF_INET) {
		return ((const sockaddr_in&)address).sin_addr.s_addr == INADDR_ANY;
	}
	const uint8* bytes = ((const sockaddr_in6&)address).sin6_addr.s6_addr;
	for (int i = 0; i < 16; i++) {
		if (bytes[i] != 0)
			return false;
	}
	return true;
}


/*!	The network namespace's rules, after the address was read: it has a
	loopback interface and nothing else. bind() (\a create) to the
	unspecified address binds loopback, to loopback is allowed, to anything
	else EADDRNOTAVAIL; a destination (connect(), sendto(), sendmsg()) that
	is not loopback is ENETUNREACH (no route); the unspecified one, as
	Linux, means this host's loopback. Abstract AF_UNIX names get the
	namespace's tag.
*/
static int64
netns_filter(sockaddr_storage* address, socklen_t* _length, bool create)
{
	switch (address->ss_family) {
		case AF_INET:
		case AF_INET6:
			if (is_loopback(*address))
				return 0;
			if (is_unspecified(*address)) {
				if (address->ss_family == AF_INET) {
					((sockaddr_in*)address)->sin_addr.s_addr
						= B_HOST_TO_BENDIAN_INT32(INADDR_LOOPBACK);
				} else {
					uint8* bytes = ((sockaddr_in6*)address)->sin6_addr.s6_addr;
					bytes[15] = 1;
				}
				return 0;
			}
			return create ? -LX_EADDRNOTAVAIL : -LX_ENETUNREACH;

		case AF_UNIX:
		{
			sockaddr_un* un = (sockaddr_un*)address;
			size_t nameLength = un->sun_len > offsetof(sockaddr_un, sun_path)
				? un->sun_len - offsetof(sockaddr_un, sun_path) : 0;
			// review fix round 2 (PR B finding 5): a bind() is always
			// tagged, the autobind form included; a destination in the
			// autobind form is left alone (it names a socket the stack
			// autobound, which has no tag: the connect residual, section
			// 4.4)
			if (nameLength < 2 || un->sun_path[0] != '\0'
				|| (!create && is_autobind_name(un->sun_path, nameLength))) {
				return 0;
			}
			if (nameLength + kAbstractTagLength > LX_UNIX_PATH_MAX
				|| nameLength + kAbstractTagLength > sizeof(un->sun_path)) {
				return -LX_EINVAL;
			}
			memmove(un->sun_path + 1 + kAbstractTagLength, un->sun_path + 1,
				nameLength - 1);
			abstract_tag(un->sun_path + 1);
			un->sun_len += kAbstractTagLength;
			*_length = un->sun_len;
			return 0;
		}
	}
	return 0;
}


/*!	Reads a Linux socket address (address_from_linux_plain()) and applies
	the caller's network namespace's rules (R4 PR B).
*/
static int64
address_from_linux(uint64 userAddress, uint32 length,
	sockaddr_storage* address, socklen_t* _length, bool create)
{
	int64 result = address_from_linux_plain(userAddress, length, address,
		_length, create);
	if (result != 0)
		return result;
	if (!renguin_netns_active()) {
		// review fix round 2 (PR B finding 5): outside a network namespace
		// no abstract name may be bound under a namespace's tag; R5: nor
		// reached (a team that knows the tag got through before)
		if (address->ss_family == AF_UNIX) {
			const sockaddr_un* un = (const sockaddr_un*)address;
			size_t nameLength = un->sun_len
					> offsetof(sockaddr_un, sun_path)
				? un->sun_len - offsetof(sockaddr_un, sun_path) : 0;
			if (nameLength >= 4 && un->sun_path[0] == '\0'
				&& memcmp(un->sun_path + 1, "\x01rn", 3) == 0) {
				return create ? -LX_EINVAL : -LX_ECONNREFUSED;
			}
		}
		return 0;
	}
	return netns_filter(address, _length, create);
}


/*!	Writes the Haiku socket address \a address (of \a length bytes) to the
	Linux program as a Linux one, truncated to the buffer's size as Linux
	does; the full length goes to \a userLength.
*/
static int64
address_to_linux(const sockaddr* address, socklen_t length,
	uint64 userAddress, uint64 userLength)
{
	if (userAddress == 0 || userLength == 0)
		return 0;

	uint32 bufferLength;
	if (renguin_copy_in(&bufferLength, userLength, sizeof(bufferLength))
			!= B_OK) {
		return -LX_EFAULT;
	}
	if ((int32)bufferLength < 0)
		return -LX_EINVAL;

	uint8 out[sizeof(linux_sockaddr_un) + 4];
	memset(out, 0, sizeof(out));
	uint32 outLength = 0;

	int family = length >= 2 ? address->sa_family : AF_UNSPEC;
	switch (family) {
		case AF_INET:
		{
			const sockaddr_in* in = (const sockaddr_in*)address;
			linux_sockaddr_in* lx = (linux_sockaddr_in*)out;
			lx->sin_family = LX_AF_INET;
			lx->sin_port = in->sin_port;
			lx->sin_addr = in->sin_addr.s_addr;
			outLength = sizeof(linux_sockaddr_in);
			break;
		}
		case AF_INET6:
		{
			const sockaddr_in6* in6 = (const sockaddr_in6*)address;
			linux_sockaddr_in6* lx = (linux_sockaddr_in6*)out;
			lx->sin6_family = LX_AF_INET6;
			lx->sin6_port = in6->sin6_port;
			lx->sin6_flowinfo = in6->sin6_flowinfo;
			memcpy(lx->sin6_addr, &in6->sin6_addr, 16);
			lx->sin6_scope_id = in6->sin6_scope_id;
			outLength = sizeof(linux_sockaddr_in6);
			break;
		}
		case AF_UNIX:
		{
			const sockaddr_un* un = (const sockaddr_un*)address;
			linux_sockaddr_un* lx = (linux_sockaddr_un*)out;
			lx->sun_family = LX_AF_UNIX;
			size_t pathRoom = length > offsetof(sockaddr_un, sun_path)
				? length - offsetof(sockaddr_un, sun_path) : 0;
			// Haiku's unnamed address: a null byte or two (an unbound
			// socket) or the empty address of 16 null bytes
			bool unnamed = pathRoom <= 2 || un->sun_path[1] == '\0';
			if (!unnamed && un->sun_path[0] == '\0') {
				// an abstract name (or an internal ID): its bytes up to the
				// address length, as Linux reports them
				size_t nameLength = min_c(min_c(pathRoom,
					sizeof(un->sun_path)), (size_t)LX_UNIX_PATH_MAX);
				size_t end = min_c((size_t)un->sun_len,
					offsetof(sockaddr_un, sun_path) + nameLength);
				nameLength = end > offsetof(sockaddr_un, sun_path)
					? end - offsetof(sockaddr_un, sun_path) : 0;
				memcpy(lx->sun_path, un->sun_path, nameLength);
				// R4 PR B: the caller's own network namespace's tag goes
				if (renguin_netns_active()
					&& nameLength >= 1 + kAbstractTagLength) {
					char tag[kAbstractTagLength];
					abstract_tag(tag);
					if (memcmp(lx->sun_path + 1, tag, kAbstractTagLength)
							== 0) {
						memmove(lx->sun_path + 1,
							lx->sun_path + 1 + kAbstractTagLength,
							nameLength - 1 - kAbstractTagLength);
						nameLength -= kAbstractTagLength;
						memset(lx->sun_path + nameLength, 0,
							kAbstractTagLength);
					}
				}
				outLength = offsetof(linux_sockaddr_un, sun_path) + nameLength;
				break;
			}
			char path[sizeof(un->sun_path) + 1];
			size_t pathLength = strnlen(un->sun_path,
				min_c(pathRoom, sizeof(un->sun_path)));
			memcpy(path, un->sun_path, pathLength);
			path[pathLength] = '\0';
			renguin_host_to_linux_path(path);
			pathLength = strnlen(path, LX_UNIX_PATH_MAX - 1);
			memcpy(lx->sun_path, path, pathLength);
			// Linux reports the family plus the path and its NUL; an
			// unnamed socket is just the family.
			outLength = pathLength == 0 ? sizeof(uint16)
				: offsetof(linux_sockaddr_un, sun_path) + pathLength + 1;
			break;
		}
		default:
			((linux_sockaddr*)out)->sa_family = family_from_haiku(family);
			outLength = sizeof(uint16);
			break;
	}

	uint32 copy = min_c(bufferLength, outLength);
	if (copy > 0 && renguin_copy_out(userAddress, out, copy) != B_OK)
		return -LX_EFAULT;
	if (renguin_copy_out(userLength, &outLength, sizeof(outLength)) != B_OK)
		return -LX_EFAULT;
	return 0;
}


static int
msg_flags_to_haiku(uint64 flags)
{
	int result = 0;
	if ((flags & LX_MSG_OOB) != 0)
		result |= MSG_OOB;
	if ((flags & LX_MSG_PEEK) != 0)
		result |= MSG_PEEK;
	if ((flags & LX_MSG_DONTROUTE) != 0)
		result |= MSG_DONTROUTE;
	if ((flags & LX_MSG_DONTWAIT) != 0)
		result |= MSG_DONTWAIT;
	if ((flags & LX_MSG_EOR) != 0)
		result |= MSG_EOR;
	if ((flags & LX_MSG_WAITALL) != 0)
		result |= MSG_WAITALL;
	if ((flags & LX_MSG_NOSIGNAL) != 0)
		result |= MSG_NOSIGNAL;
	if ((flags & LX_MSG_CMSG_CLOEXEC) != 0)
		result |= MSG_CMSG_CLOEXEC;
	if ((flags & LX_MSG_TRUNC) != 0)
		result |= MSG_TRUNC;
	// MSG_MORE (corking) and MSG_CONFIRM are hints; dropped.
	return result;
}


static uint32
msg_flags_from_haiku(int flags)
{
	uint32 result = 0;
	if ((flags & MSG_OOB) != 0)
		result |= LX_MSG_OOB;
	if ((flags & MSG_EOR) != 0)
		result |= LX_MSG_EOR;
	if ((flags & MSG_TRUNC) != 0)
		result |= LX_MSG_TRUNC;
	if ((flags & MSG_CTRUNC) != 0)
		result |= LX_MSG_CTRUNC;
	return result;
}


// #pragma mark - netlink


/*!	One netlink socket: the user's end (held by reference, so the pointer
	stays unique while the entry exists) and the kernel end the replies are
	written to. An entry whose user end has no open descriptor left is
	released the next time the table is searched.
*/
struct NetlinkSocket {
	file_descriptor*	user;
	int					kernelFD;
	uint32				portID;
	int					protocol;
	uint32				groups;		// R8: NETLINK_KOBJECT_UEVENT groups
	team_id				creator;	// whose socket() made it (the cap)
	bool				reserved;	// a slot taken while the pair is made
	bool				inNetNamespace;
		// made in a network namespace: gets no uevents (PR #99 review)
};

// PR #99 review: a larger table and a cap per team, so that one team
// cannot take every netlink socket (NETLINK_ROUTE is how libcs list
// interfaces).
static const int kMaxNetlinkSockets = 256;
static const int kMaxNetlinkSocketsPerTeam = 32;
static NetlinkSocket sNetlinkSockets[kMaxNetlinkSockets];
static mutex sNetlinkLock = MUTEX_INITIALIZER("renguin netlink");
static int32 sNetlinkCount = 0;
	// entries in use: read() and write() look only when there are any


/*!	R5: the port ID a netlink socket gets when it binds or sends without
	one: the caller's process ID as the caller sees it (Linux's
	netlink_autobind(): task_tgid_vnr()), so that inside a PID namespace a
	program finds its own number in the replies (bubblewrap checks
	nlmsg_pid against getpid()).
*/
static uint32
renguin_netlink_own_port()
{
	return (uint32)renguin_pid_view(thread_get_current_thread()->team->id);
}


static void
netlink_collect_locked()
{
	for (int i = 0; i < kMaxNetlinkSockets; i++) {
		NetlinkSocket& socket = sNetlinkSockets[i];
		if (socket.user != NULL && atomic_get(&socket.user->open_count) <= 0) {
			put_fd(socket.user);
			_kern_close(socket.kernelFD);
			socket.user = NULL;
			atomic_add(&sNetlinkCount, -1);
		}
	}
}


/*!	Returns the netlink entry for the caller's \a fd with sNetlinkLock held,
	or NULL (and the lock not held).
*/
static NetlinkSocket*
netlink_lookup(int fd)
{
	file_descriptor* descriptor = get_fd(get_current_io_context(false), fd);
	if (descriptor == NULL)
		return NULL;
	mutex_lock(&sNetlinkLock);
	for (int i = 0; i < kMaxNetlinkSockets; i++) {
		if (sNetlinkSockets[i].user == descriptor) {
			put_fd(descriptor);
			return &sNetlinkSockets[i];
		}
	}
	mutex_unlock(&sNetlinkLock);
	put_fd(descriptor);
	return NULL;
}


static bool
is_netlink(int fd)
{
	NetlinkSocket* socket = netlink_lookup(fd);
	if (socket == NULL)
		return false;
	mutex_unlock(&sNetlinkLock);
	return true;
}


/*!	PR #99 review: whether the calling team is in a network namespace of
	its own. Uevents describe the host's devices, which Linux sends only
	to the initial network namespace's sockets.
*/
static bool
in_network_namespace()
{
	return renguin_netns_active();
}


static int64
netlink_socket(int protocol, uint64 flags)
{
	if (protocol != LX_NETLINK_ROUTE && protocol != LX_NETLINK_KOBJECT_UEVENT)
		return -LX_EPROTONOSUPPORT;

	// A slot first (PR #99 review): when the table or the team's share is
	// full nothing is made. (The old order made the socket pair and, with
	// no slot, closed its kernel end before the user's end, which a KDEBUG
	// kernel stopped on: UnixDatagramEndpoint::Free()'s assertion.)
	team_id team = thread_get_current_thread()->team->id;
	NetlinkSocket* slot = NULL;
	{
		MutexLocker locker(sNetlinkLock);
		netlink_collect_locked();
		int32 own = 0;
		for (int i = 0; i < kMaxNetlinkSockets; i++) {
			NetlinkSocket& socket = sNetlinkSockets[i];
			if (socket.user == NULL && !socket.reserved) {
				if (slot == NULL)
					slot = &socket;
			} else if (socket.creator == team)
				own++;
		}
		if (slot == NULL || own >= kMaxNetlinkSocketsPerTeam)
			return -LX_ENOBUFS;
		slot->reserved = true;
		slot->creator = team;
	}

	int fds[2];
	status_t status = kernel_socketpair(AF_UNIX, SOCK_DGRAM, fds);
	if (status != B_OK) {
		MutexLocker locker(sNetlinkLock);
		slot->reserved = false;
		return renguin_encode(status);
	}

	io_context* kernelContext = get_current_io_context(true);
	io_context* userContext = get_current_io_context(false);

	// Move fds[0] into the caller's table. new_fd() counts the open
	// itself (fix/unix-dgram-free: an extra inc_fd_open_count() here left
	// the user's end one open too many, so closing it never ran the
	// socket's close hook, its netlink entry was never collected, and on
	// the table-full path the last put_fd() freed an endpoint that had not
	// been closed: UnixDatagramEndpoint::Free()'s KDEBUG assertion).
	file_descriptor* descriptor = get_fd(kernelContext, fds[0]);
	int fd = -1;
	if (descriptor != NULL) {
		fd = new_fd(userContext, descriptor);
		if (fd < 0)
			put_fd(descriptor);		// the reference get_fd() took
	}
	if (fd < 0) {
		// the user's end first, then the kernel's (the order the normal
		// close takes)
		_kern_close(fds[0]);
		_kern_close(fds[1]);
		MutexLocker locker(sNetlinkLock);
		slot->reserved = false;
		return descriptor == NULL ? -LX_ENOMEM : renguin_encode(fd);
	}
	_kern_close(fds[0]);
		// the caller's slot now holds the reference get_fd() took and the
		// open new_fd() counted

	if ((flags & LX_SOCK_CLOEXEC) != 0)
		_user_fcntl(fd, F_SETFD, FD_CLOEXEC);
	if ((flags & LX_SOCK_NONBLOCK) != 0)
		_user_fcntl(fd, F_SETFL, O_NONBLOCK);
	// Replies are written without blocking; a program that never reads
	// loses them (ENOBUFS on Linux).
	_kern_fcntl(fds[1], F_SETFL, O_NONBLOCK);

	MutexLocker locker(sNetlinkLock);
	inc_fd_ref_count(descriptor);
	slot->user = descriptor;
	slot->reserved = false;
	atomic_add(&sNetlinkCount, 1);
	slot->kernelFD = fds[1];
	slot->portID = 0;
	slot->protocol = protocol;
	slot->groups = 0;
	slot->inNetNamespace = in_network_namespace();
	TRACE("netlink socket %d (kernel %d)\n", fd, fds[1]);
	return fd;
}


// Interfaces as Linux programs see them.

struct NetInterface {
	uint32	index;
	char	name[LX_IFNAMSIZ];
	char	haikuName[IF_NAMESIZE];
	uint32	flags;			// Linux IFF_*
	uint32	mtu;
	uint16	type;			// ARPHRD_*
	uint8	hardwareAddress[16];
	uint8	hardwareLength;
};

struct NetAddress {
	uint32	index;
	uint8	family;			// Linux AF_*
	uint8	prefixLength;
	uint8	address[16];
	uint8	broadcast[4];
	bool	hasBroadcast;
};

static const int kMaxInterfaces = 16;


static uint32
interface_flags_from_haiku(int flags)
{
	uint32 result = 0;
	if ((flags & IFF_UP) != 0)
		result |= LX_IFF_UP;
	if ((flags & IFF_BROADCAST) != 0)
		result |= LX_IFF_BROADCAST;
	if ((flags & IFF_LOOPBACK) != 0)
		result |= LX_IFF_LOOPBACK | LX_IFF_RUNNING | LX_IFF_LOWER_UP;
	if ((flags & IFF_POINTOPOINT) != 0)
		result |= LX_IFF_POINTOPOINT;
	if ((flags & IFF_NOARP) != 0)
		result |= LX_IFF_NOARP;
	if ((flags & IFF_PROMISC) != 0)
		result |= LX_IFF_PROMISC;
	if ((flags & IFF_ALLMULTI) != 0)
		result |= LX_IFF_ALLMULTI;
	if ((flags & IFF_MULTICAST) != 0)
		result |= LX_IFF_MULTICAST;
	if ((flags & IFF_LINK) != 0)
		result |= LX_IFF_RUNNING | LX_IFF_LOWER_UP;
	return result;
}


static int
prefix_length(const uint8* mask, size_t bytes)
{
	int length = 0;
	for (size_t i = 0; i < bytes; i++) {
		uint8 byte = mask[i];
		while ((byte & 0x80) != 0) {
			length++;
			byte <<= 1;
		}
		if (byte != 0 || mask[i] != 0xff)
			break;
	}
	return length;
}


/*!	A kernel-side socket of the given Haiku family for interface queries,
	or a negative error. The caller closes it with _kern_close().
*/
static int
query_socket(int family)
{
	return kernel_socket(family, SOCK_DGRAM, 0);
}


static int
interface_request(int socket, const char* haikuName, int op, ifreq* request)
{
	memset(request, 0, sizeof(*request));
	strlcpy(request->ifr_name, haikuName, IF_NAMESIZE);
	return _kern_ioctl(socket, op, request, sizeof(*request));
}


/*!	Fills \a interfaces with Haiku's interfaces under their Linux names;
	returns how many.
*/
static int
collect_interfaces(NetInterface* interfaces, int maxCount)
{
	int linkSocket = query_socket(AF_LINK);
	if (linkSocket < 0)
		return 0;

	const size_t kBufferSize = 4096;
	uint8* buffer = (uint8*)malloc(kBufferSize);
	if (buffer == NULL) {
		_kern_close(linkSocket);
		return 0;
	}
	MemoryDeleter bufferDeleter(buffer);

	ifconf config;
	config.ifc_len = kBufferSize;
	config.ifc_buf = buffer;
	if (_kern_ioctl(linkSocket, SIOCGIFCONF, &config, sizeof(config))
			!= B_OK) {
		_kern_close(linkSocket);
		return 0;
	}

	int count = 0, ethernet = 0;
	uint8* position = buffer;
	uint8* end = buffer + config.ifc_len;
	while (position + IF_NAMESIZE + 2 <= end && count < maxCount) {
		ifreq* entry = (ifreq*)position;
		position += _SIZEOF_ADDR_IFREQ(*entry);

		NetInterface& interface = interfaces[count];
		memset(&interface, 0, sizeof(interface));
		strlcpy(interface.haikuName, entry->ifr_name, IF_NAMESIZE);

		ifreq request;
		if (interface_request(linkSocket, interface.haikuName, SIOCGIFINDEX,
				&request) != B_OK) {
			continue;
		}
		interface.index = request.ifr_index;
		int haikuFlags = 0;
		if (interface_request(linkSocket, interface.haikuName, SIOCGIFFLAGS,
				&request) == B_OK) {
			haikuFlags = request.ifr_flags;
		}
		// R4 PR B: a network namespace has its loopback interface only
		if ((haikuFlags & IFF_LOOPBACK) == 0 && renguin_netns_active())
			continue;
		interface.flags = interface_flags_from_haiku(haikuFlags);
		interface.mtu = 1500;
		if (interface_request(linkSocket, interface.haikuName, SIOCGIFMTU,
				&request) == B_OK) {
			interface.mtu = request.ifr_mtu;
		}

		const sockaddr_dl* link = (const sockaddr_dl*)&entry->ifr_addr;
		if (link->sdl_family == AF_LINK) {
			interface.hardwareLength = min_c(link->sdl_alen,
				sizeof(interface.hardwareAddress));
			memcpy(interface.hardwareAddress, LLADDR(link),
				interface.hardwareLength);
		}

		// Haiku's link layer does not tell Wi-Fi from Ethernet (both are
		// IFT_ETHER), so every other interface is "ethN"; Linux programs
		// rarely care, and the hardware type is Ethernet for both.
		if ((haikuFlags & IFF_LOOPBACK) != 0) {
			strcpy(interface.name, "lo");
			interface.type = LX_ARPHRD_LOOPBACK;
			interface.hardwareLength = 6;
			memset(interface.hardwareAddress, 0, 6);
			if (interface.mtu == 0)
				interface.mtu = 65536;
		} else {
			snprintf(interface.name, sizeof(interface.name), "eth%d",
				ethernet++);
			interface.type = interface.hardwareLength == 6
				? LX_ARPHRD_ETHER : LX_ARPHRD_NONE;
		}
		count++;
	}

	_kern_close(linkSocket);
	return count;
}


static const NetInterface*
find_interface_by_index(const NetInterface* interfaces, int count,
	uint32 index)
{
	for (int i = 0; i < count; i++) {
		if (interfaces[i].index == index)
			return &interfaces[i];
	}
	return NULL;
}


static const NetInterface*
find_interface_by_name(const NetInterface* interfaces, int count,
	const char* name, bool haiku)
{
	for (int i = 0; i < count; i++) {
		if (strcmp(haiku ? interfaces[i].haikuName : interfaces[i].name,
				name) == 0) {
			return &interfaces[i];
		}
	}
	return NULL;
}


/*!	The first address of each interface for the Haiku \a family (AF_INET
	or AF_INET6), as Haiku's SIOCGIFCONF reports one per interface.
*/
static int
collect_addresses(int family, const NetInterface* interfaces,
	int interfaceCount, NetAddress* addresses, int maxCount)
{
	int socket = query_socket(family);
	if (socket < 0)
		return 0;

	const size_t kBufferSize = 4096;
	uint8* buffer = (uint8*)malloc(kBufferSize);
	if (buffer == NULL) {
		_kern_close(socket);
		return 0;
	}
	MemoryDeleter bufferDeleter(buffer);

	ifconf config;
	config.ifc_len = kBufferSize;
	config.ifc_buf = buffer;
	if (_kern_ioctl(socket, SIOCGIFCONF, &config, sizeof(config)) != B_OK) {
		_kern_close(socket);
		return 0;
	}

	int count = 0;
	uint8* position = buffer;
	uint8* end = buffer + config.ifc_len;
	while (position + IF_NAMESIZE + 2 <= end && count < maxCount) {
		ifreq* entry = (ifreq*)position;
		position += _SIZEOF_ADDR_IFREQ(*entry);
		if (entry->ifr_addr.sa_family != family)
			continue;

		const NetInterface* interface = find_interface_by_name(interfaces,
			interfaceCount, entry->ifr_name, true);
		if (interface == NULL)
			continue;

		NetAddress& address = addresses[count];
		memset(&address, 0, sizeof(address));
		address.index = interface->index;
		address.family = family_from_haiku(family);

		ifreq request;
		if (family == AF_INET) {
			const sockaddr_in* in = (const sockaddr_in*)&entry->ifr_addr;
			if (in->sin_addr.s_addr == 0)
				continue;
			memcpy(address.address, &in->sin_addr, 4);
			address.prefixLength = 32;
			if (interface_request(socket, entry->ifr_name, SIOCGIFNETMASK,
					&request) == B_OK
				&& request.ifr_mask.sa_family == AF_INET) {
				address.prefixLength = prefix_length((const uint8*)
					&((sockaddr_in*)&request.ifr_mask)->sin_addr, 4);
			}
			if ((interface->flags & LX_IFF_BROADCAST) != 0
				&& interface_request(socket, entry->ifr_name, SIOCGIFBRDADDR,
					&request) == B_OK
				&& request.ifr_broadaddr.sa_family == AF_INET) {
				memcpy(address.broadcast,
					&((sockaddr_in*)&request.ifr_broadaddr)->sin_addr, 4);
				address.hasBroadcast = true;
			}
		} else {
			const sockaddr_in6* in6 = (const sockaddr_in6*)&entry->ifr_addr;
			static const uint8 kZero[16] = {};
			if (memcmp(&in6->sin6_addr, kZero, 16) == 0)
				continue;
			memcpy(address.address, &in6->sin6_addr, 16);
			address.prefixLength = 128;
			if (interface_request(socket, entry->ifr_name, SIOCGIFNETMASK,
					&request) == B_OK
				&& request.ifr_mask.sa_family == AF_INET6) {
				address.prefixLength = prefix_length((const uint8*)
					&((sockaddr_in6*)&request.ifr_mask)->sin6_addr, 16);
			}
		}
		count++;
	}

	_kern_close(socket);
	return count;
}


/*!	Builds netlink messages into a buffer and sends each as one datagram on
	the kernel end of a netlink socket. One message per datagram keeps every
	reply far below the smallest buffer libcs read with (4 KiB).
*/
class NetlinkWriter {
public:
	NetlinkWriter(int fd, uint32 sequence, uint32 portID)
		:
		fFD(fd),
		fSequence(sequence),
		fPortID(portID),
		fLength(0),
		fStatus(B_OK)
	{
	}

	void* Begin(uint16 type, uint16 flags, size_t payloadSize)
	{
		memset(fBuffer, 0, sizeof(fBuffer));
		linux_nlmsghdr* header = (linux_nlmsghdr*)fBuffer;
		header->nlmsg_type = type;
		header->nlmsg_flags = flags;
		header->nlmsg_seq = fSequence;
		header->nlmsg_pid = fPortID;
		fLength = LX_NLMSG_HDRLEN + LX_NLMSG_ALIGN(payloadSize);
		return fBuffer + LX_NLMSG_HDRLEN;
	}

	void Attribute(uint16 type, const void* data, size_t length)
	{
		size_t total = LX_RTA_ALIGN(sizeof(linux_rtattr) + length);
		if (fLength + total > sizeof(fBuffer))
			return;
		linux_rtattr* attribute = (linux_rtattr*)(fBuffer + fLength);
		attribute->rta_len = sizeof(linux_rtattr) + length;
		attribute->rta_type = type;
		memcpy(attribute + 1, data, length);
		fLength += total;
	}

	void AttributeString(uint16 type, const char* string)
	{
		Attribute(type, string, strlen(string) + 1);
	}

	void AttributeU32(uint16 type, uint32 value)
	{
		Attribute(type, &value, sizeof(value));
	}

	void End()
	{
		((linux_nlmsghdr*)fBuffer)->nlmsg_len = fLength;
		ssize_t sent = kernel_send(fFD, fBuffer, fLength);
		TRACE("netlink reply type %u len %zu -> %zd\n",
			((linux_nlmsghdr*)fBuffer)->nlmsg_type, fLength, sent);
		if (sent < 0 && fStatus == B_OK)
			fStatus = sent;
	}

	void Done(uint16 flags)
	{
		int32* error = (int32*)Begin(LX_NLMSG_DONE, flags, sizeof(int32));
		*error = 0;
		End();
	}

	void Error(int linuxErrno, const linux_nlmsghdr* request)
	{
		uint8* payload = (uint8*)Begin(LX_NLMSG_ERROR, 0,
			sizeof(int32) + sizeof(linux_nlmsghdr));
		*(int32*)payload = -linuxErrno;
		memcpy(payload + sizeof(int32), request, sizeof(linux_nlmsghdr));
		End();
	}

	status_t Status() const	{ return fStatus; }

private:
	int		fFD;
	uint32	fSequence;
	uint32	fPortID;
	size_t	fLength;
	status_t fStatus;
	uint8	fBuffer[1024];
};


static void
netlink_links(NetlinkWriter& writer, const linux_nlmsghdr* request,
	const uint8* payload, size_t payloadLength)
{
	NetInterface interfaces[kMaxInterfaces];
	int count = collect_interfaces(interfaces, kMaxInterfaces);

	bool dump = (request->nlmsg_flags & LX_NLM_F_DUMP) != 0;
	int32 wantIndex = 0;
	if (!dump && payloadLength >= sizeof(linux_ifinfomsg))
		wantIndex = ((const linux_ifinfomsg*)payload)->ifi_index;

	bool found = false;
	for (int i = 0; i < count; i++) {
		const NetInterface& interface = interfaces[i];
		if (!dump && (int32)interface.index != wantIndex)
			continue;
		found = true;
		linux_ifinfomsg* info = (linux_ifinfomsg*)writer.Begin(
			LX_RTM_NEWLINK, dump ? LX_NLM_F_MULTI : 0,
			sizeof(linux_ifinfomsg));
		info->ifi_family = LX_AF_UNSPEC;
		info->ifi_type = interface.type;
		info->ifi_index = interface.index;
		info->ifi_flags = interface.flags;
		info->ifi_change = 0xffffffff;
		writer.AttributeString(LX_IFLA_IFNAME, interface.name);
		writer.AttributeU32(LX_IFLA_MTU, interface.mtu);
		writer.AttributeU32(LX_IFLA_TXQLEN, 1000);
		uint8 operState = (interface.flags & LX_IFF_LOWER_UP) != 0
			? LX_IF_OPER_UP : LX_IF_OPER_DOWN;
		if ((interface.flags & LX_IFF_LOOPBACK) != 0)
			operState = LX_IF_OPER_UNKNOWN;
		writer.Attribute(LX_IFLA_OPERSTATE, &operState, 1);
		if (interface.hardwareLength > 0) {
			writer.Attribute(LX_IFLA_ADDRESS, interface.hardwareAddress,
				interface.hardwareLength);
			uint8 broadcast[16];
			memset(broadcast, (interface.flags & LX_IFF_LOOPBACK) != 0
				? 0 : 0xff, sizeof(broadcast));
			writer.Attribute(LX_IFLA_BROADCAST, broadcast,
				interface.hardwareLength);
		}
		writer.End();
	}

	if (dump)
		writer.Done(LX_NLM_F_MULTI);
	else if (!found)
		writer.Error(LX_ENODEV, request);
}


static void
netlink_addresses(NetlinkWriter& writer, const linux_nlmsghdr* request,
	const uint8* payload, size_t payloadLength)
{
	NetInterface interfaces[kMaxInterfaces];
	int interfaceCount = collect_interfaces(interfaces, kMaxInterfaces);

	int wantFamily = LX_AF_UNSPEC;
	if (payloadLength >= 1)
		wantFamily = payload[0];

	NetAddress addresses[kMaxInterfaces * 2];
	int count = 0;
	if (wantFamily == LX_AF_UNSPEC || wantFamily == LX_AF_INET) {
		count += collect_addresses(AF_INET, interfaces, interfaceCount,
			addresses + count, kMaxInterfaces);
	}
	if (wantFamily == LX_AF_UNSPEC || wantFamily == LX_AF_INET6) {
		count += collect_addresses(AF_INET6, interfaces, interfaceCount,
			addresses + count, kMaxInterfaces);
	}

	for (int i = 0; i < count; i++) {
		const NetAddress& address = addresses[i];
		const NetInterface* interface = find_interface_by_index(interfaces,
			interfaceCount, address.index);
		size_t length = address.family == LX_AF_INET ? 4 : 16;

		linux_ifaddrmsg* message = (linux_ifaddrmsg*)writer.Begin(
			LX_RTM_NEWADDR, LX_NLM_F_MULTI, sizeof(linux_ifaddrmsg));
		message->ifa_family = address.family;
		message->ifa_prefixlen = address.prefixLength;
		message->ifa_flags = LX_IFA_F_PERMANENT;
		bool loopback = interface != NULL
			&& (interface->flags & LX_IFF_LOOPBACK) != 0;
		message->ifa_scope = loopback ? LX_RT_SCOPE_HOST
			: (address.family == LX_AF_INET6 && address.address[0] == 0xfe
				&& (address.address[1] & 0xc0) == 0x80)
				? LX_RT_SCOPE_LINK : LX_RT_SCOPE_UNIVERSE;
		message->ifa_index = address.index;
		writer.Attribute(LX_IFA_ADDRESS, address.address, length);
		if (address.family == LX_AF_INET) {
			writer.Attribute(LX_IFA_LOCAL, address.address, length);
			if (address.hasBroadcast)
				writer.Attribute(LX_IFA_BROADCAST, address.broadcast, 4);
			if (interface != NULL)
				writer.AttributeString(LX_IFA_LABEL, interface->name);
		}
		writer.AttributeU32(LX_IFA_FLAGS, LX_IFA_F_PERMANENT);
		writer.End();
	}
	writer.Done(LX_NLM_F_MULTI);
}


static void
netlink_routes_for_family(NetlinkWriter& writer, int haikuFamily,
	const NetInterface* interfaces, int interfaceCount)
{
	int socket = query_socket(haikuFamily);
	if (socket < 0)
		return;

	ifconf config;
	config.ifc_len = sizeof(config.ifc_value);
	if (_kern_ioctl(socket, SIOCGRTSIZE, &config, sizeof(config)) != B_OK
		|| config.ifc_value <= 0) {
		_kern_close(socket);
		return;
	}
	size_t size = config.ifc_value;
	if (size > 64 * 1024)
		size = 64 * 1024;
	uint8* buffer = (uint8*)malloc(size);
	if (buffer == NULL) {
		_kern_close(socket);
		return;
	}
	MemoryDeleter bufferDeleter(buffer);
	config.ifc_len = size;
	config.ifc_buf = buffer;
	if (_kern_ioctl(socket, SIOCGRTTABLE, &config, sizeof(config)) != B_OK) {
		_kern_close(socket);
		return;
	}
	_kern_close(socket);

	size_t addressLength = haikuFamily == AF_INET ? 4 : 16;
	const size_t kBaseSize = IF_NAMESIZE + sizeof(route_entry);
	uint8* position = buffer;
	uint8* end = buffer + size;
	while (position + kBaseSize <= end) {
		ifreq* entry = (ifreq*)position;
		route_entry& route = entry->ifr_route;
		size_t recordSize = kBaseSize;
		// The stack lays the addresses out right behind the entry and
		// points at them in the caller's buffer, which is this one.
		sockaddr* destination = route.destination;
		sockaddr* mask = route.mask;
		sockaddr* gateway = route.gateway;
		if (destination != NULL)
			recordSize += destination->sa_len;
		if (mask != NULL)
			recordSize += mask->sa_len;
		if (gateway != NULL)
			recordSize += gateway->sa_len;
		if (position + recordSize > end || recordSize == kBaseSize)
			break;
		position += recordSize;

		const NetInterface* interface = find_interface_by_name(interfaces,
			interfaceCount, entry->ifr_name, true);
		if (interface == NULL)
			continue;

		const uint8* destinationBytes = NULL;
		const uint8* gatewayBytes = NULL;
		int prefix = 0;
		if (haikuFamily == AF_INET) {
			if (destination != NULL && destination->sa_family == AF_INET)
				destinationBytes = (const uint8*)
					&((sockaddr_in*)destination)->sin_addr;
			if (mask != NULL && mask->sa_family == AF_INET)
				prefix = prefix_length((const uint8*)
					&((sockaddr_in*)mask)->sin_addr, 4);
			if (gateway != NULL && gateway->sa_family == AF_INET)
				gatewayBytes = (const uint8*)
					&((sockaddr_in*)gateway)->sin_addr;
		} else {
			if (destination != NULL && destination->sa_family == AF_INET6)
				destinationBytes = (const uint8*)
					&((sockaddr_in6*)destination)->sin6_addr;
			if (mask != NULL && mask->sa_family == AF_INET6)
				prefix = prefix_length((const uint8*)
					&((sockaddr_in6*)mask)->sin6_addr, 16);
			if (gateway != NULL && gateway->sa_family == AF_INET6)
				gatewayBytes = (const uint8*)
					&((sockaddr_in6*)gateway)->sin6_addr;
		}
		if ((route.flags & RTF_DEFAULT) != 0)
			prefix = 0;
		else if ((route.flags & RTF_HOST) != 0)
			prefix = addressLength * 8;

		linux_rtmsg* message = (linux_rtmsg*)writer.Begin(LX_RTM_NEWROUTE,
			LX_NLM_F_MULTI, sizeof(linux_rtmsg));
		message->rtm_family = family_from_haiku(haikuFamily);
		message->rtm_dst_len = prefix;
		message->rtm_table = LX_RT_TABLE_MAIN;
		message->rtm_protocol = (route.flags & RTF_STATIC) != 0
			? LX_RTPROT_BOOT : LX_RTPROT_KERNEL;
		bool local = (route.flags & RTF_LOCAL) != 0
			|| (interface->flags & LX_IFF_LOOPBACK) != 0;
		message->rtm_scope = (route.flags & RTF_GATEWAY) != 0
			? LX_RT_SCOPE_UNIVERSE
			: local ? LX_RT_SCOPE_HOST : LX_RT_SCOPE_LINK;
		message->rtm_type = LX_RTN_UNICAST;
		writer.AttributeU32(LX_RTA_TABLE, LX_RT_TABLE_MAIN);
		if (prefix > 0 && destinationBytes != NULL)
			writer.Attribute(LX_RTA_DST, destinationBytes, addressLength);
		if ((route.flags & RTF_GATEWAY) != 0 && gatewayBytes != NULL)
			writer.Attribute(LX_RTA_GATEWAY, gatewayBytes, addressLength);
		writer.AttributeU32(LX_RTA_OIF, interface->index);
		writer.End();
	}
}


static void
netlink_routes(NetlinkWriter& writer, const linux_nlmsghdr* request,
	const uint8* payload, size_t payloadLength)
{
	NetInterface interfaces[kMaxInterfaces];
	int interfaceCount = collect_interfaces(interfaces, kMaxInterfaces);

	int wantFamily = payloadLength >= 1 ? payload[0] : LX_AF_UNSPEC;
	if (wantFamily == LX_AF_UNSPEC || wantFamily == LX_AF_INET)
		netlink_routes_for_family(writer, AF_INET, interfaces, interfaceCount);
	if (wantFamily == LX_AF_UNSPEC || wantFamily == LX_AF_INET6) {
		netlink_routes_for_family(writer, AF_INET6, interfaces,
			interfaceCount);
	}
	writer.Done(LX_NLM_F_MULTI);
}


/*!	R5: whether \a request (RTM_NEWADDR or RTM_NEWLINK) asks for nothing
	but what the namespace's loopback already is: 127.0.0.1/8 or ::1/128 on
	it, or it up. Its index is the one the namespace's interface list
	shows (collect_interfaces(), "lo" only inside a namespace).
*/
static bool
netlink_loopback_request(const linux_nlmsghdr* request, const uint8* payload,
	size_t payloadLength)
{
	NetInterface interfaces[kMaxInterfaces];
	int interfaceCount = collect_interfaces(interfaces, kMaxInterfaces);
	int32 loopbackIndex = -1;
	for (int i = 0; i < interfaceCount; i++) {
		if ((interfaces[i].flags & LX_IFF_LOOPBACK) != 0)
			loopbackIndex = (int32)interfaces[i].index;
	}
	if (loopbackIndex < 0)
		return false;

	if (request->nlmsg_type == LX_RTM_NEWLINK) {
		if (payloadLength < sizeof(linux_ifinfomsg))
			return false;
		const linux_ifinfomsg* info = (const linux_ifinfomsg*)payload;
		// only IFF_UP may change, and only to up; attributes (a new name,
		// an MTU) are not accepted
		return info->ifi_index == loopbackIndex
			&& (info->ifi_change & ~(uint32)LX_IFF_UP) == 0
			&& (info->ifi_change == 0
				|| (info->ifi_flags & LX_IFF_UP) != 0)
			&& LX_NLMSG_ALIGN(sizeof(linux_ifinfomsg)) >= payloadLength;
	}

	if (payloadLength < sizeof(linux_ifaddrmsg))
		return false;
	const linux_ifaddrmsg* address = (const linux_ifaddrmsg*)payload;
	if ((int32)address->ifa_index != loopbackIndex)
		return false;
	static const uint8 kLoopback4[4] = { 127, 0, 0, 1 };
	static const uint8 kLoopback6[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
		0, 0, 0, 1 };
	const uint8* expected;
	size_t expectedLength;
	if (address->ifa_family == LX_AF_INET && address->ifa_prefixlen == 8) {
		expected = kLoopback4;
		expectedLength = sizeof(kLoopback4);
	} else if (address->ifa_family == LX_AF_INET6
		&& address->ifa_prefixlen == 128) {
		expected = kLoopback6;
		expectedLength = sizeof(kLoopback6);
	} else
		return false;
	// every attribute is IFA_LOCAL or IFA_ADDRESS with that address, or a
	// harmless one (IFA_FLAGS, IFA_CACHEINFO); at least one address
	size_t offset = LX_NLMSG_ALIGN(sizeof(linux_ifaddrmsg));
	bool sawAddress = false;
	while (offset + 4 <= payloadLength) {
		uint16 attributeLength = *(const uint16*)(payload + offset);
		uint16 attributeType = *(const uint16*)(payload + offset + 2);
		if (attributeLength < 4 || offset + attributeLength > payloadLength)
			return false;
		const uint8* value = payload + offset + 4;
		size_t valueLength = attributeLength - 4;
		if (attributeType == LX_IFA_LOCAL || attributeType == LX_IFA_ADDRESS) {
			if (valueLength != expectedLength
				|| memcmp(value, expected, expectedLength) != 0) {
				return false;
			}
			sawAddress = true;
		} else if (attributeType != LX_IFA_FLAGS
			&& attributeType != LX_IFA_CACHEINFO) {
			return false;
		}
		offset += LX_NLMSG_ALIGN(attributeLength);
	}
	return sawAddress;
}


/*!	Answers the netlink requests in \a data (\a length bytes, already in
	the kernel) on \a socket's kernel end.
*/
static void
netlink_handle(NetlinkSocket* socket, const uint8* data, size_t length)
{
	if (socket->protocol == LX_NETLINK_KOBJECT_UEVENT) {
		// R8: what a program sends on a uevent socket (a device manager's
		// rebroadcast) goes nowhere; only Renguin's own uevents are sent
		return;
	}
	while (length >= sizeof(linux_nlmsghdr)) {
		const linux_nlmsghdr* request = (const linux_nlmsghdr*)data;
		if (request->nlmsg_len < sizeof(linux_nlmsghdr)
			|| request->nlmsg_len > length) {
			break;
		}
		const uint8* payload = data + LX_NLMSG_HDRLEN;
		size_t payloadLength = request->nlmsg_len > LX_NLMSG_HDRLEN
			? request->nlmsg_len - LX_NLMSG_HDRLEN : 0;

		NetlinkWriter writer(socket->kernelFD, request->nlmsg_seq,
			socket->portID);
		TRACE("netlink request type %u flags %#x\n", request->nlmsg_type,
			request->nlmsg_flags);
		switch (request->nlmsg_type) {
			case LX_RTM_GETLINK:
				netlink_links(writer, request, payload, payloadLength);
				break;
			case LX_RTM_GETADDR:
				netlink_addresses(writer, request, payload, payloadLength);
				break;
			case LX_RTM_GETROUTE:
				netlink_routes(writer, request, payload, payloadLength);
				break;
			case LX_RTM_GETNEIGH:
			case LX_RTM_GETRULE:
				// Nothing to list: an empty dump.
				if ((request->nlmsg_flags & LX_NLM_F_DUMP) != 0)
					writer.Done(LX_NLM_F_MULTI);
				else
					writer.Error(LX_EOPNOTSUPP, request);
				break;
			case LX_NLMSG_NOOP:
				break;
			case LX_RTM_NEWADDR:
			case LX_RTM_NEWLINK:
				// R5: inside a network namespace, what bubblewrap's
				// --unshare-net does to bring loopback up (loopback's own
				// address, link up) is what loopback already is: an
				// acknowledgement. Anything else stays EPERM.
				if (renguin_netns_active()
					&& netlink_loopback_request(request, payload,
						payloadLength)) {
					if ((request->nlmsg_flags & LX_NLM_F_ACK) != 0)
						writer.Error(0, request);
					break;
				}
				writer.Error(LX_EPERM, request);
				break;
			default:
				// Changing interfaces, addresses or routes is Haiku's
				// network preferences' job; NEW/DEL/SET requests are even
				// numbers below 100 other than the GET ones above.
				writer.Error(request->nlmsg_type < 100 ? LX_EPERM
					: LX_EOPNOTSUPP, request);
				break;
		}

		size_t advance = LX_NLMSG_ALIGN(request->nlmsg_len);
		if (advance >= length)
			break;
		data += advance;
		length -= advance;
	}
}


static int64
netlink_send(NetlinkSocket* socket, uint64 buffer, uint64 length)
{
	// called with sNetlinkLock held
	if (length > 16 * 1024)
		return -LX_EMSGSIZE;
	uint8* data = (uint8*)malloc(length + 1);
	if (data == NULL)
		return -LX_ENOMEM;
	MemoryDeleter dataDeleter(data);
	if (renguin_copy_in(data, buffer, length) != B_OK)
		return -LX_EFAULT;
	if (socket->portID == 0)
		socket->portID = renguin_netlink_own_port();
	netlink_handle(socket, data, length);
	return length;
}


static ssize_t gather_iovecs(uint64 userIovecs, uint64 count, uint8* buffer,
	size_t size);


/*!	write() and writev() on a netlink socket send requests, as send() does
	(busybox's ip writes its requests). \a _handled is false for any other
	descriptor.
*/
int64
renguin_netlink_write(int fd, uint64 buffer, uint64 length, bool vector,
	bool* _handled)
{
	*_handled = false;
	if (atomic_get(&sNetlinkCount) == 0)
		return 0;
	NetlinkSocket* netlink = netlink_lookup(fd);
	if (netlink == NULL)
		return 0;
	*_handled = true;

	int64 result;
	if (vector) {
		uint8* data = (uint8*)malloc(16 * 1024);
		if (data == NULL)
			result = -LX_ENOMEM;
		else {
			ssize_t bytes = gather_iovecs(buffer, length, data, 16 * 1024);
			if (bytes >= 0) {
				if (netlink->portID == 0) {
					netlink->portID
						= renguin_netlink_own_port();
				}
				netlink_handle(netlink, data, bytes);
			}
			result = bytes;
			free(data);
		}
	} else
		result = netlink_send(netlink, buffer, length);
	mutex_unlock(&sNetlinkLock);
	return result;
}


/*!	Gathers the bytes described by a Linux iovec array into a kernel buffer
	(netlink requests are small).
*/
static ssize_t
gather_iovecs(uint64 userIovecs, uint64 count, uint8* buffer, size_t size)
{
	if (count > 1024)
		return -LX_EMSGSIZE;
	size_t total = 0;
	for (uint64 i = 0; i < count; i++) {
		linux_iovec iovec;
		if (renguin_copy_in(&iovec, userIovecs + i * sizeof(iovec),
				sizeof(iovec)) != B_OK) {
			return -LX_EFAULT;
		}
		if (iovec.iov_len > size - total)
			return -LX_EMSGSIZE;
		if (renguin_copy_in(buffer + total, iovec.iov_base, iovec.iov_len) != B_OK)
			return -LX_EFAULT;
		total += iovec.iov_len;
	}
	return total;
}


static int64
netlink_name_out(NetlinkSocket* socket, uint64 userAddress, uint64 userLength,
	bool local)
{
	if (userAddress == 0 || userLength == 0)
		return 0;
	linux_sockaddr_nl address;
	memset(&address, 0, sizeof(address));
	address.nl_family = LX_AF_NETLINK;
	if (local) {
		if (socket->portID == 0)
			socket->portID = renguin_netlink_own_port();
		address.nl_pid = socket->portID;
	}
	uint32 bufferLength;
	if (renguin_copy_in(&bufferLength, userLength, sizeof(bufferLength))
			!= B_OK) {
		return -LX_EFAULT;
	}
	uint32 outLength = sizeof(address);
	if (renguin_copy_out(userAddress, &address,
			min_c(bufferLength, outLength)) != B_OK
		|| renguin_copy_out(userLength, &outLength, sizeof(outLength))
			!= B_OK) {
		return -LX_EFAULT;
	}
	return 0;
}


// #pragma mark - uevents (R8)


/*!	Sends one uevent datagram to every NETLINK_KOBJECT_UEVENT socket in
	\a group (a bit, 1 << (n - 1)). Called from sysfs.cpp's uevent thread,
	a kernel thread: the kernel ends are the kernel team's descriptors, and
	the credentials a receiver gets (SO_PASSCRED) are the kernel's, uid 0.
	A socket whose queue is full loses the message (Linux: ENOBUFS).
*/
void
renguin_uevent_broadcast(uint32 group, const void* data, size_t length)
{
	if (atomic_get(&sNetlinkCount) == 0)
		return;
	MutexLocker locker(sNetlinkLock);
	netlink_collect_locked();
	for (int i = 0; i < kMaxNetlinkSockets; i++) {
		NetlinkSocket& socket = sNetlinkSockets[i];
		if (socket.user == NULL
			|| socket.protocol != LX_NETLINK_KOBJECT_UEVENT
			|| (socket.groups & group) == 0 || socket.inNetNamespace) {
			continue;
		}
		kernel_send(socket.kernelFD, data, length);
	}
}


/*!	R8: the interfaces as Linux programs see them, for /sys/class/net. */
int32
renguin_net_interface_list(renguin_net_interface* list, int32 maxCount)
{
	NetInterface interfaces[kMaxInterfaces];
	int count = collect_interfaces(interfaces, kMaxInterfaces);
	if (count < 0)
		return 0;
	int32 result = 0;
	for (int i = 0; i < count && result < maxCount; i++) {
		renguin_net_interface& out = list[result++];
		memset(&out, 0, sizeof(out));
		out.index = interfaces[i].index;
		strlcpy(out.name, interfaces[i].name, sizeof(out.name));
		out.flags = interfaces[i].flags;
		out.mtu = interfaces[i].mtu;
		out.type = interfaces[i].type;
		out.address_length = min_c(interfaces[i].hardwareLength,
			sizeof(out.address));
		memcpy(out.address, interfaces[i].hardwareAddress,
			out.address_length);
	}
	return result;
}


// #pragma mark - socket calls


// #pragma mark - IPv4-mapped IPv6 addresses (batch 11)


/*!	Linux lets an AF_INET6 socket reach IPv4 peers through IPv4-mapped
	addresses (::ffff:a.b.c.d; IPV6_V6ONLY off by default), and glibc and
	musl resolvers, Node, Python and Java rely on it ("dual-stack"
	lookups). Haiku's AF_INET6 sockets do not carry IPv4. So when a Linux
	program binds, connects or sends to a mapped address on a fresh
	AF_INET6 socket, the socket is replaced in place (same descriptor
	number, flags, close-on-exec, reuse and keep-alive options) by an
	AF_INET one, and from then on the addresses it reports (getsockname,
	getpeername, accept, recvfrom, recvmsg) are given back mapped again,
	as Linux reports them. Sockets accepted on such a socket are mapped
	too. A socket already bound to an IPv6 address is not replaced (the
	call then fails as Haiku's stack decides). Not done: one socket
	bound to [::] receiving IPv4 as well (that needs two sockets).
*/
static const int kMaxMapped = 128;
static file_descriptor* sMapped[kMaxMapped];
static mutex sMappedLock = MUTEX_INITIALIZER("renguin v4-mapped");
static int32 sMappedCount = 0;


static bool
is_v4_mapped(const sockaddr_storage& address)
{
	if (address.ss_family != AF_INET6)
		return false;
	const uint8* bytes = ((const sockaddr_in6&)address).sin6_addr.s6_addr;
	for (int i = 0; i < 10; i++) {
		if (bytes[i] != 0)
			return false;
	}
	return bytes[10] == 0xff && bytes[11] == 0xff;
}


//!	::ffff:a.b.c.d (and port) as an AF_INET address.
static void
unmap_address(sockaddr_storage& address, socklen_t& length)
{
	sockaddr_in6 in6 = (sockaddr_in6&)address;
	sockaddr_in in;
	memset(&in, 0, sizeof(in));
	in.sin_len = sizeof(in);
	in.sin_family = AF_INET;
	in.sin_port = in6.sin6_port;
	memcpy(&in.sin_addr.s_addr, in6.sin6_addr.s6_addr + 12, 4);
	memset(&address, 0, sizeof(address));
	memcpy(&address, &in, sizeof(in));
	length = sizeof(in);
}


//!	An AF_INET address as ::ffff:a.b.c.d, for a mapped socket.
static void
map_address(sockaddr_storage& address, socklen_t& length)
{
	if (address.ss_family != AF_INET)
		return;
	sockaddr_in in = (sockaddr_in&)address;
	sockaddr_in6 in6;
	memset(&in6, 0, sizeof(in6));
	in6.sin6_len = sizeof(in6);
	in6.sin6_family = AF_INET6;
	in6.sin6_port = in.sin_port;
	in6.sin6_addr.s6_addr[10] = 0xff;
	in6.sin6_addr.s6_addr[11] = 0xff;
	memcpy(in6.sin6_addr.s6_addr + 12, &in.sin_addr.s_addr, 4);
	memset(&address, 0, sizeof(address));
	memcpy(&address, &in6, sizeof(in6));
	length = sizeof(in6);
}


static bool
is_mapped_socket(int fd)
{
	if (atomic_get(&sMappedCount) == 0)
		return false;
	file_descriptor* descriptor = get_fd(get_current_io_context(false), fd);
	if (descriptor == NULL)
		return false;
	bool found = false;
	mutex_lock(&sMappedLock);
	for (int i = 0; i < kMaxMapped; i++) {
		if (sMapped[i] == descriptor) {
			found = true;
			break;
		}
	}
	mutex_unlock(&sMappedLock);
	put_fd(descriptor);
	return found;
}


static void
mark_mapped_socket(int fd)
{
	file_descriptor* descriptor = get_fd(get_current_io_context(false), fd);
	if (descriptor == NULL)
		return;
	MutexLocker locker(sMappedLock);
	int freeSlot = -1;
	for (int i = 0; i < kMaxMapped; i++) {
		// entries of closed descriptors are released here
		if (sMapped[i] != NULL
			&& atomic_get(&sMapped[i]->open_count) <= 0) {
			put_fd(sMapped[i]);
			sMapped[i] = NULL;
			atomic_add(&sMappedCount, -1);
		}
		if (sMapped[i] == descriptor) {
			put_fd(descriptor);
			return;
		}
		if (sMapped[i] == NULL && freeSlot < 0)
			freeSlot = i;
	}
	if (freeSlot < 0) {
		put_fd(descriptor);
		return;
	}
	sMapped[freeSlot] = descriptor;
		// keeps get_fd()'s reference
	atomic_add(&sMappedCount, 1);
}


static status_t
socket_option(int fd, int level, int option, int32* value)
{
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	socklen_t length = sizeof(int32);
	uint64 userValue = renguin_scratch_alloc(&scratch, sizeof(int32));
	uint64 userLength = renguin_scratch_put(&scratch, &length,
		sizeof(length));
	if (userValue == 0 || userLength == 0)
		return B_BAD_ADDRESS;
	status_t status = _user_getsockopt(fd, level, option,
		(void*)(addr_t)userValue, (socklen_t*)(addr_t)userLength);
	if (status == B_OK)
		status = renguin_copy_in(value, userValue, sizeof(int32));
	return status;
}


static void
set_socket_option(int fd, int level, int option, int32 value)
{
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 userValue = renguin_scratch_put(&scratch, &value, sizeof(value));
	if (userValue != 0) {
		_user_setsockopt(fd, level, option, (void*)(addr_t)userValue,
			sizeof(value));
	}
}


/*!	Replaces the fresh AF_INET6 socket \a fd by an AF_INET one for a mapped
	address (see above). B_OK when \a fd is an IPv4 socket afterwards.
*/
static status_t
convert_to_inet(int fd)
{
	if (is_mapped_socket(fd))
		return B_OK;

	// only unbound AF_INET6 sockets
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	sockaddr_storage local;
	socklen_t length = sizeof(local);
	uint64 userAddress = renguin_scratch_alloc(&scratch, sizeof(local));
	uint64 userLength = renguin_scratch_put(&scratch, &length,
		sizeof(length));
	if (userAddress == 0 || userLength == 0)
		return B_BAD_ADDRESS;
	status_t status = _user_getsockname(fd, (sockaddr*)(addr_t)userAddress,
		(socklen_t*)(addr_t)userLength);
	if (status != B_OK)
		return status;
	if (renguin_copy_in(&local, userAddress, sizeof(local)) != B_OK)
		return B_BAD_ADDRESS;
	if (local.ss_family != AF_INET6)
		return B_BAD_VALUE;
	if (((sockaddr_in6&)local).sin6_port != 0)
		return B_BUSY;

	int32 type = 0;
	status = socket_option(fd, SOL_SOCKET, SO_TYPE, &type);
	if (status != B_OK)
		return status;
	int32 reuseAddress = 0, reusePort = 0, keepAlive = 0, broadcast = 0;
	socket_option(fd, SOL_SOCKET, SO_REUSEADDR, &reuseAddress);
	socket_option(fd, SOL_SOCKET, SO_REUSEPORT, &reusePort);
	socket_option(fd, SOL_SOCKET, SO_KEEPALIVE, &keepAlive);
	socket_option(fd, SOL_SOCKET, SO_BROADCAST, &broadcast);
	status_t fileFlags = _user_fcntl(fd, F_GETFL, 0);
	status_t descriptorFlags = _user_fcntl(fd, F_GETFD, 0);

	int haikuType = type;
	if (fileFlags >= 0 && (fileFlags & O_NONBLOCK) != 0)
		haikuType |= SOCK_NONBLOCK;
	int inet = _user_socket(AF_INET, haikuType, 0);
	if (inet < 0)
		return inet;
	if (reuseAddress != 0)
		set_socket_option(inet, SOL_SOCKET, SO_REUSEADDR, 1);
	if (reusePort != 0)
		set_socket_option(inet, SOL_SOCKET, SO_REUSEPORT, 1);
	if (keepAlive != 0)
		set_socket_option(inet, SOL_SOCKET, SO_KEEPALIVE, 1);
	if (broadcast != 0)
		set_socket_option(inet, SOL_SOCKET, SO_BROADCAST, 1);
	int result = _user_dup2(inet, fd, descriptorFlags >= 0
		&& (descriptorFlags & FD_CLOEXEC) != 0 ? O_CLOEXEC : 0);
	_user_close(inet);
	if (result < 0)
		return result;
	mark_mapped_socket(fd);
	TRACE("socket %d: AF_INET6 replaced by AF_INET for a mapped address\n",
		fd);
	return B_OK;
}


/*!	For bind(), connect(), sendto() and sendmsg(): a mapped destination
	turns the socket into an IPv4 one and the address into an IPv4
	address. Returns 0 or a Linux error.
*/
static int64
prepare_mapped(int fd, sockaddr_storage& address, socklen_t& length)
{
	if (!is_v4_mapped(address) && !(address.ss_family == AF_INET6
			&& is_mapped_socket(fd))) {
		return 0;
	}
	if (!is_v4_mapped(address)) {
		// a real IPv6 address on a socket that became IPv4
		return renguin_encode(ENETUNREACH);
	}
	status_t status = convert_to_inet(fd);
	if (status != B_OK)
		return 0;
			// leave it to Haiku's stack (it refuses as before)
	unmap_address(address, length);
	return 0;
}


/*!	Addresses reported to the program on a mapped socket are mapped
	again (Linux reports AF_INET6 for an AF_INET6 socket).
*/
static void
report_mapped(int fd, sockaddr_storage& address, socklen_t& length)
{
	if (address.ss_family == AF_INET && is_mapped_socket(fd))
		map_address(address, length);
}


/*!	Batch 20 (LTP socket01, socketpair01): Linux's checks of socket() and
	socketpair() arguments, in its order, before Haiku sees them. A type
	outside 1..10 is EINVAL (sock_create()). For AF_INET and AF_INET6 a
	protocol that does not belong to the type is EPROTONOSUPPORT, as
	inet_create() finds no entry for it; raw sockets have no protocol 0
	entry either (EPROTONOSUPPORT before any privilege check). Returns 0
	or a Linux error.
*/
static int64
check_socket_arguments(int64 family, int kind, int64 protocol)
{
	if (kind <= 0 || kind > 10)
		return -LX_EINVAL;
	if (family != LX_AF_INET && family != LX_AF_INET6)
		return 0;
	switch (kind) {
		case SOCK_STREAM:
			// TCP, and MPTCP (262)
			return protocol == 0 || protocol == IPPROTO_TCP
				|| protocol == 262 ? 0 : -LX_EPROTONOSUPPORT;
		case SOCK_DGRAM:
			// UDP, UDP-Lite (136), ping sockets (ICMP, ICMPv6)
			return protocol == 0 || protocol == IPPROTO_UDP
				|| protocol == 136
				|| protocol == (family == LX_AF_INET ? 1 : 58)
				? 0 : -LX_EPROTONOSUPPORT;
		case SOCK_RAW:
			return protocol == 0 ? -LX_EPROTONOSUPPORT : 0;
	}
	return 0;
}


int64
renguin_sys_socket(int64 family, uint64 type, int64 protocol)
{
	if (family == LX_AF_NETLINK)
		return netlink_socket((int)protocol, type);

	int haikuFamily = family_to_haiku((int)family);
	if (haikuFamily < 0 || haikuFamily == AF_UNSPEC)
		return -LX_EAFNOSUPPORT;
	int kind = type & LX_SOCK_TYPE_MASK;
	// R4 PR B: no raw sockets in a network namespace: Haiku's reach the
	// real interfaces (section 4.4; Linux gives the namespace's owner
	// CAP_NET_RAW there)
	if (kind == SOCK_RAW && renguin_netns_active())
		return -LX_EPERM;
	if ((type & ~(uint64)(LX_SOCK_TYPE_MASK | LX_SOCK_NONBLOCK
			| LX_SOCK_CLOEXEC)) != 0) {
		return -LX_EINVAL;
	}
	int64 check = check_socket_arguments(family, kind, protocol);
	if (check != 0)
		return check;
	if (kind != SOCK_STREAM && kind != SOCK_DGRAM && kind != SOCK_RAW
		&& kind != SOCK_SEQPACKET) {
		return -LX_ESOCKTNOSUPPORT;
	}
	int haikuType = kind;
	if ((type & LX_SOCK_NONBLOCK) != 0)
		haikuType |= SOCK_NONBLOCK;
	if ((type & LX_SOCK_CLOEXEC) != 0)
		haikuType |= SOCK_CLOEXEC;
	// Linux accepts IPPROTO_IP (0) and the type's own protocol.
	int fd = _user_socket(haikuFamily, haikuType, (int)protocol);
	if (fd == B_NOT_SUPPORTED)
		return -LX_EPROTONOSUPPORT;
	return renguin_encode(fd);
}


int64
renguin_sys_socketpair(int64 family, uint64 type, int64 protocol, uint64 fds)
{
	int kind = type & LX_SOCK_TYPE_MASK;
	// batch 20 (LTP socketpair01): the arguments are checked as socket()
	// checks them before AF_INET's missing socketpair() is EOPNOTSUPP
	if (family != LX_AF_UNIX && family != LX_AF_INET
		&& family != LX_AF_INET6) {
		return -LX_EAFNOSUPPORT;
	}
	int64 check = check_socket_arguments(family, kind, protocol);
	if (check != 0)
		return check;
	if (family != LX_AF_UNIX)
		return -LX_EOPNOTSUPP;
	// Haiku answers B_BAD_VALUE for a NULL array; Linux EFAULT
	if (fds == 0)
		return -LX_EFAULT;
	int haikuType = kind;
	if ((type & LX_SOCK_NONBLOCK) != 0)
		haikuType |= SOCK_NONBLOCK;
	if ((type & LX_SOCK_CLOEXEC) != 0)
		haikuType |= SOCK_CLOEXEC;
	// The int[2] layout is the same; the program's buffer is used as is.
	return renguin_encode(_user_socketpair(AF_UNIX, haikuType, (int)protocol,
		(int*)(addr_t)fds));
}


// #pragma mark - R5: loopback ports per network namespace


/*!	R5: which network namespace an IPv4/IPv6 port on the shared loopback
	belongs to. Haiku has one network stack, so Renguin keeps the ports
	that sockets of a network namespace bound (explicitly, or loopback
	port 0 from netns_bind_unbound()), and refuses, with ECONNREFUSED, a
	connect(), sendto() or sendmsg() to a loopback port that is not the
	caller's: inside a namespace, any (protocol, port) the namespace did
	not bind (the host's services and other namespaces'); outside, one a
	namespace bound. bubblewrap's --unshare-net gets Linux's answer.
	An entry holds a reference to the socket's descriptor and lives while
	the descriptor is open (open_count > 0), as the netlink table does;
	the reference does not keep the socket bound. When the table is full a
	new port is not entered: the namespace's own peers then get
	ECONNREFUSED for it (fails closed; a line in the syslog).
*/
struct NetnsPort {
	file_descriptor*	user;
	uint32				namespaceInode;		// renguin_netns_inode()
	int32				family;				// AF_INET or AF_INET6 (PR #108
											// review: separate port spaces)
	int32				type;				// SOCK_STREAM or SOCK_DGRAM
	uint16				port;				// network order
};

static const int kMaxNetnsPorts = 4096;
static const int kMaxNetnsPortsPerNamespace = 1024;
	// PR #108 review: no namespace takes the whole table; second round:
	// room for browsers and servers (each entry about 24 bytes)
static NetnsPort sNetnsPorts[kMaxNetnsPorts];
static mutex sNetnsPortLock = MUTEX_INITIALIZER("renguin netns ports");
static int32 sNetnsPortCount = 0;
	// entries in use: a socket outside any namespace looks only when
	// there are any
static int32 sNetnsPortHigh = 0;
	// one past the highest slot ever used: the scans stop there


/*!	PR #108 review, second round: the references the table drops, put
	after sNetnsPortLock is unlocked (a last put_fd() frees the socket,
	which takes the stack's locks). Not able to grow, an entry is dropped
	under the lock, as before.
*/
struct NetnsDropList {
	file_descriptor*	stack[32];
	file_descriptor**	items;
	int32				count;
	int32				capacity;

	NetnsDropList() : items(stack), count(0), capacity(32) {}

	~NetnsDropList()
	{
		for (int32 i = 0; i < count; i++)
			put_fd(items[i]);
		if (items != stack)
			free(items);
	}

	//! Takes \a entry's reference out of the table (under the lock).
	void Take(NetnsPort& entry)
	{
		if (count == capacity) {
			file_descriptor** larger = (file_descriptor**)malloc(
				sizeof(file_descriptor*) * capacity * 2);
			if (larger == NULL)
				put_fd(entry.user);
			else {
				memcpy(larger, items, sizeof(file_descriptor*) * count);
				if (items != stack)
					free(items);
				items = larger;
				capacity *= 2;
			}
		}
		if (count < capacity && entry.user != NULL)
			items[count++] = entry.user;
		entry.user = NULL;
		atomic_add(&sNetnsPortCount, -1);
	}
};


static void
netns_ports_collect_locked(NetnsDropList& drops)
{
	for (int i = 0; i < sNetnsPortHigh; i++) {
		NetnsPort& entry = sNetnsPorts[i];
		if (entry.user != NULL && atomic_get(&entry.user->open_count) <= 0)
			drops.Take(entry);
	}
}


static int socket_family(int fd);


//! The socket type (SO_TYPE) of \a fd, read into kernel memory; 0: none
static int32
socket_type_of(int fd)
{
	int32 type = 0;
	socklen_t length = sizeof(type);
	if (socket_getsockopt_kernel(fd, SOL_SOCKET, SO_TYPE, &type, &length)
			!= B_OK) {
		return 0;
	}
	return type;
}


static uint16
port_of(const sockaddr_storage& address)
{
	return address.ss_family == AF_INET
		? ((const sockaddr_in&)address).sin_port
		: ((const sockaddr_in6&)address).sin6_port;
}


/*!	R5: enters the port \a fd is bound to as the calling network
	namespace's (nothing outside a namespace, for a socket with no port,
	or of another kind than stream and datagram).
*/
static void
netns_port_register(int fd)
{
	if (!renguin_netns_active())
		return;
	// PR #108 review, second round: one lookup of \a fd's number (a
	// sibling thread can give it to another socket at any time): the
	// description is taken into the kernel's table, and its address, type
	// and the entry are all of that one description
	int kernelFD = dup_foreign_fd(team_get_current_team_id(), fd, true);
	if (kernelFD < 0)
		return;
	sockaddr_storage local;
	memset(&local, 0, sizeof(local));
	socklen_t length = sizeof(local);
	int32 type = 0;
	socklen_t typeLength = sizeof(type);
	file_descriptor* descriptor = NULL;
	if (socket_getsockname_kernel_fd(kernelFD, (sockaddr*)&local,
			&length) == B_OK
		&& (local.ss_family == AF_INET || local.ss_family == AF_INET6)
		&& port_of(local) != 0
		&& socket_getsockopt_kernel_fd(kernelFD, SOL_SOCKET, SO_TYPE, &type,
			&typeLength) == B_OK
		&& (type == SOCK_STREAM || type == SOCK_DGRAM)) {
		descriptor = get_fd(get_current_io_context(true), kernelFD);
	}
	_kern_close(kernelFD);
	if (descriptor == NULL)
		return;
	const uint32 namespaceInode = renguin_netns_inode();
	NetnsDropList drops;
		// (before the locker: dropped after it unlocks)
	MutexLocker locker(sNetnsPortLock);
	netns_ports_collect_locked(drops);
	NetnsPort* free = NULL;
	int32 ours = 0;
	for (int i = 0; i < sNetnsPortHigh; i++) {
		NetnsPort& entry = sNetnsPorts[i];
		if (entry.user != NULL && entry.namespaceInode == namespaceInode)
			ours++;
		if (entry.user == descriptor) {
			// bound already (a second bind fails; nothing changes)
			put_fd(descriptor);
			return;
		}
		if (entry.user == NULL && free == NULL)
			free = &entry;
	}
	if (free == NULL && sNetnsPortHigh < kMaxNetnsPorts)
		free = &sNetnsPorts[sNetnsPortHigh++];
	if (free == NULL || ours >= kMaxNetnsPortsPerNamespace) {
		put_fd(descriptor);
		static int32 sLogged = 0;
		if (atomic_add(&sLogged, 1) == 0) {
			dprintf("renguin: the table of network namespace ports is "
				"full (%d, %d per namespace); a port is not entered\n",
				kMaxNetnsPorts, kMaxNetnsPortsPerNamespace);
		}
		return;
	}
	free->user = descriptor;
	free->namespaceInode = namespaceInode;
	free->family = local.ss_family;
	free->type = type;
	free->port = port_of(local);
	atomic_add(&sNetnsPortCount, 1);
}


/*!	PR #108 review: a network namespace that ends takes its ports with it
	(simplens.cpp), so that a namespace later given its inode number finds
	none of them.
*/
void
renguin_netns_ports_purge(uint32 namespaceInode)
{
	NetnsDropList drops;
		// (before the locker: dropped after it unlocks)
	MutexLocker locker(sNetnsPortLock);
	for (int i = 0; i < sNetnsPortHigh; i++) {
		NetnsPort& entry = sNetnsPorts[i];
		if (entry.user != NULL && entry.namespaceInode == namespaceInode)
			drops.Take(entry);
	}
}


/*!	R5: whether the loopback destination \a destination may be reached by
	\a fd's kind of socket from the calling team's network namespace (0),
	or not (ECONNREFUSED). Destinations off loopback are not this rule's
	(netns_filter() made them ENETUNREACH inside a namespace).
*/
static int64
netns_loopback_check(int fd, const sockaddr_storage& destination)
{
	if (destination.ss_family != AF_INET && destination.ss_family != AF_INET6)
		return 0;
	if (!is_loopback(destination) && !is_unspecified(destination))
		return 0;
	const bool inNamespace = renguin_netns_active();
	if (!inNamespace && atomic_get(&sNetnsPortCount) == 0)
		return 0;
	const uint16 port = port_of(destination);
	const int32 type = socket_type_of(fd);
	const uint32 namespaceInode = inNamespace ? renguin_netns_inode() : 0;
	bool ours = false, aNamespaces = false;
	{
		MutexLocker locker(sNetnsPortLock);
		for (int i = 0; i < sNetnsPortHigh; i++) {
			const NetnsPort& entry = sNetnsPorts[i];
			// a closed socket's entry (collected at the next register)
			if (entry.user != NULL
				&& atomic_get(&entry.user->open_count) <= 0) {
				continue;
			}
			// PR #108 review, HIGH 1: Haiku's stack keeps a port space per
			// family (prepare_mapped() made a v4-mapped destination AF_INET)
			if (entry.user == NULL || entry.port != port || entry.type != type
				|| entry.family != destination.ss_family) {
				continue;
			}
			aNamespaces = true;
			if (inNamespace && entry.namespaceInode == namespaceInode)
				ours = true;
		}
	}
	if (inNamespace)
		return ours ? 0 : -LX_ECONNREFUSED;
	return aNamespaces ? -LX_ECONNREFUSED : 0;
}


/*!	R4 PR B review, finding 1: in a network namespace, an IPv4 or IPv6
	socket that has no local address yet (unspecified, port 0) is bound to
	loopback port 0 before listen(), connect(), sendto() and sendmsg(): the
	stack would otherwise bind the unspecified address, reachable from off
	the host. The local address is read into kernel memory
	(socket_getsockname_kernel()), not through user memory.
*/
static int64
netns_bind_unbound(int fd)
{
	if (!renguin_netns_active())
		return 0;
	sockaddr_storage local;
	memset(&local, 0, sizeof(local));
	socklen_t length = sizeof(local);
	if (socket_getsockname_kernel(fd, (sockaddr*)&local, &length) != B_OK)
		return 0;
	if (local.ss_family != AF_INET && local.ss_family != AF_INET6)
		return 0;
	uint16 port = local.ss_family == AF_INET
		? ((sockaddr_in&)local).sin_port : ((sockaddr_in6&)local).sin6_port;
	if (port != 0 || !is_unspecified(local))
		return 0;
	sockaddr_storage loopback;
	memset(&loopback, 0, sizeof(loopback));
	if (local.ss_family == AF_INET) {
		sockaddr_in& in = (sockaddr_in&)loopback;
		in.sin_len = sizeof(sockaddr_in);
		in.sin_family = AF_INET;
		in.sin_addr.s_addr = B_HOST_TO_BENDIAN_INT32(INADDR_LOOPBACK);
	} else {
		sockaddr_in6& in6 = (sockaddr_in6&)loopback;
		in6.sin6_len = sizeof(sockaddr_in6);
		in6.sin6_family = AF_INET6;
		in6.sin6_addr.s6_addr[15] = 1;
	}
	status_t status = socket_bind_kernel(fd, (sockaddr*)&loopback,
		loopback.ss_len);
	if (status == B_OK)
		netns_port_register(fd);		// R5
	// EINVAL: bound in between by another thread; that bind was filtered
	return status == B_OK || status == B_BAD_VALUE ? 0 : renguin_encode(status);
}


int64
renguin_sys_bind(int fd, uint64 address, uint64 length)
{
	NetlinkSocket* netlink = netlink_lookup(fd);
	if (netlink != NULL) {
		TRACE("netlink bind(%d)\n", fd);
		linux_sockaddr_nl local;
		int64 result = 0;
		if (length < sizeof(local)
			|| renguin_copy_in(&local, address, sizeof(local)) != B_OK) {
			result = -LX_EINVAL;
		} else if (local.nl_family != LX_AF_NETLINK)
			result = -LX_EINVAL;
		else {
			netlink->portID = local.nl_pid != 0 ? local.nl_pid
				: (uint32)renguin_netlink_own_port();
			if (netlink->protocol == LX_NETLINK_KOBJECT_UEVENT)
				netlink->groups = local.nl_groups;
		}
		bool start = netlink->protocol == LX_NETLINK_KOBJECT_UEVENT
			&& netlink->groups != 0;
		mutex_unlock(&sNetlinkLock);
		if (start)
			renguin_uevent_start();
				// outside sNetlinkLock: it takes other modules' locks
		return result;
	}

	sockaddr_storage haiku;
	socklen_t haikuLength;
	int64 result = address_from_linux(address, length, &haiku, &haikuLength,
		true);
	if (result != 0)
		return result;
	result = prepare_mapped(fd, haiku, haikuLength);
	if (result != 0)
		return result;
	status_t bindStatus;
	if (renguin_netns_active()) {
		// R4 PR B review, finding 2: the checked address from kernel
		// memory, never through the user stack
		bindStatus = socket_bind_kernel(fd, (sockaddr*)&haiku, haikuLength);
		if (bindStatus == B_OK)
			netns_port_register(fd);		// R5
	} else {
		renguin_scratch scratch;
		renguin_scratch_init(&scratch);
		uint64 user = renguin_scratch_put(&scratch, &haiku, haikuLength);
		if (user == 0)
			return -LX_EFAULT;
		bindStatus = _user_bind(fd, (sockaddr*)(addr_t)user, haikuLength);
	}
	TRACE("bind(%d, family %d len %d) -> %#" B_PRIx32 "\n", fd,
		haiku.ss_family, (int)haikuLength, bindStatus);
	return renguin_encode(bindStatus);
}


/*!	True when \a fd is a connected IPv4/IPv6 datagram socket whose local
	address stayed unspecified, meaning the stack found no route to the peer.
	PR B review fix round 3: the socket type and the local address are read
	into kernel memory, never back from the caller's stack, where a sibling
	thread could fake a datagram socket with no route.
*/
static bool
datagram_connect_unroutable(int fd)
{
	int32 type = 0;
	socklen_t typeLength = sizeof(type);
	if (socket_getsockopt_kernel(fd, SOL_SOCKET, SO_TYPE, &type,
			&typeLength) != B_OK
		|| type != SOCK_DGRAM) {
		return false;
	}

	sockaddr_storage local;
	socklen_t length = sizeof(local);
	memset(&local, 0, sizeof(local));
	if (socket_getsockname_kernel(fd, (sockaddr*)&local, &length) != B_OK)
		return false;
	if (local.ss_family == AF_INET)
		return ((sockaddr_in&)local).sin_addr.s_addr == INADDR_ANY;
	if (local.ss_family == AF_INET6) {
		const uint8* bytes = ((sockaddr_in6&)local).sin6_addr.s6_addr;
		for (int i = 0; i < 16; i++) {
			if (bytes[i] != 0)
				return false;
		}
		return true;
	}
	return false;
}


int64
renguin_sys_connect(int fd, uint64 address, uint64 length)
{
	NetlinkSocket* netlink = netlink_lookup(fd);
	if (netlink != NULL) {
		mutex_unlock(&sNetlinkLock);
		return 0;		// connecting to the kernel (port 0)
	}

	sockaddr_storage haiku;
	socklen_t haikuLength;
	int64 result = address_from_linux(address, length, &haiku, &haikuLength,
		false);
	if (result != 0)
		return result;
	result = prepare_mapped(fd, haiku, haikuLength);
	if (result != 0)
		return result;
	// R5: loopback ports are the network namespace's own
	result = netns_loopback_check(fd, haiku);
	if (result != 0)
		return result;
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 user = 0;
	status_t connectStatus;
	if (renguin_netns_active()) {
		// R4 PR B review, findings 1 and 2: loopback as the local address,
		// and the checked destination from kernel memory
		result = netns_bind_unbound(fd);
		if (result != 0)
			return result;
		connectStatus = socket_connect_kernel(fd, (sockaddr*)&haiku,
			haikuLength);
	} else {
		user = renguin_scratch_put(&scratch, &haiku, haikuLength);
		if (user == 0)
			return -LX_EFAULT;
		connectStatus = _user_connect(fd, (sockaddr*)(addr_t)user,
			haikuLength);
	}
	TRACE("connect(%d, family %d len %d) -> %#" B_PRIx32 "\n", fd,
		haiku.ss_family, (int)haikuLength, connectStatus);
	result = renguin_encode(connectStatus);
	if (result == -LX_EINTR)
		renguin_set_restart(RENGUIN_RESTART_SYS, NULL);
	// PR B review fix round 3: not inside a network namespace, where
	// netns_bind_unbound() gave the socket loopback as its local address
	// and every destination is loopback; elsewhere the check and the undo
	// go through kernel memory only
	if (result == 0 && !renguin_netns_active()
		&& (haiku.ss_family == AF_INET || haiku.ss_family == AF_INET6)
		&& datagram_connect_unroutable(fd)) {
		// Linux fails connect() on a datagram socket with ENETUNREACH when
		// there is no route to the peer. Haiku accepts it and leaves the
		// local address unspecified. Resolvers (musl's RFC 6724 sorting in
		// getaddrinfo) probe reachability this way, so match Linux and undo
		// the association.
		sockaddr unspec = {};
		unspec.sa_len = sizeof(unspec);
		unspec.sa_family = AF_UNSPEC;
		socket_connect_kernel(fd, &unspec, sizeof(unspec));
		TRACE("connect(%d): no route, ENETUNREACH\n", fd);
		return renguin_encode(ENETUNREACH);
	}
	return result;
}


int64
renguin_sys_listen(int fd, int64 backlog)
{
	if (backlog < 0)
		backlog = 0;
	// R4 PR B review, finding 1: a listening socket in a network namespace
	// that was never bound listens on loopback, not on every interface
	int64 bound = netns_bind_unbound(fd);
	if (bound != 0)
		return bound;
	status_t status = _user_listen(fd, (int)min_c(backlog, SOMAXCONN));
	TRACE("listen(%d) -> %#" B_PRIx32 "\n", fd, status);
	return renguin_encode(status);
}


int64
renguin_sys_accept4(int fd, uint64 address, uint64 length, uint64 flags)
{
	if ((flags & ~(uint64)(LX_SOCK_NONBLOCK | LX_SOCK_CLOEXEC)) != 0)
		return -LX_EINVAL;
	int haikuFlags = 0;
	if ((flags & LX_SOCK_NONBLOCK) != 0)
		haikuFlags |= SOCK_NONBLOCK;
	if ((flags & LX_SOCK_CLOEXEC) != 0)
		haikuFlags |= SOCK_CLOEXEC;

	// Haiku's accept() always wants a length cell, even without an
	// address buffer (Linux allows both to be NULL).
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 userAddress = 0;
	socklen_t haikuLength = address != 0 ? sizeof(sockaddr_storage) : 0;
	uint64 userLength = renguin_scratch_put(&scratch, &haikuLength,
		sizeof(haikuLength));
	if (userLength == 0)
		return -LX_EFAULT;
	if (address != 0) {
		userAddress = renguin_scratch_alloc(&scratch,
			sizeof(sockaddr_storage));
		if (userAddress == 0)
			return -LX_EFAULT;
	}

	int accepted = _user_accept(fd, (sockaddr*)(addr_t)userAddress,
		(socklen_t*)(addr_t)userLength, haikuFlags);
	TRACE("accept4(%d, %#" B_PRIx64 ") -> %d\n", fd, address, accepted);
	if (accepted < 0) {
		int64 result = accepted == B_TIMED_OUT ? -LX_EAGAIN
			: renguin_encode(accepted);
		if (result == -LX_EINTR)
			renguin_set_restart(RENGUIN_RESTART_SYS, NULL);
		return result;
	}

	// batch 11: what a mapped listener accepts is mapped as well
	if (is_mapped_socket(fd))
		mark_mapped_socket(accepted);

	if (address != 0) {
		sockaddr_storage haiku;
		if (renguin_copy_in(&haikuLength, userLength, sizeof(haikuLength))
				!= B_OK
			|| renguin_copy_in(&haiku, userAddress,
				min_c(haikuLength, sizeof(haiku))) != B_OK) {
			_user_close(accepted);
			return -LX_EFAULT;
		}
		haikuLength = min_c(haikuLength, sizeof(haiku));
		report_mapped(fd, haiku, haikuLength);
		int64 result = address_to_linux((sockaddr*)&haiku, haikuLength,
			address, length);
		if (result != 0) {
			_user_close(accepted);
			return result;
		}
	}
	return accepted;
}


typedef status_t (*name_function)(int, sockaddr*, socklen_t*);


static int64
get_name(int fd, uint64 address, uint64 length, name_function function,
	bool local)
{
	// batch 20 (LTP getsockname01): unlike accept(), getsockname() and
	// getpeername() need both; Linux faults on a NULL one (EFAULT). A bad
	// descriptor is still EBADF or ENOTSOCK first.
	if (address == 0 || length == 0) {
		int32 type = socket_type_of(fd);
		if (type == 0) {
			struct stat st;
			return vfs_read_stat(fd, NULL, false, &st, false) != B_OK
				? -LX_EBADF : -LX_ENOTSOCK;
		}
		return -LX_EFAULT;
	}
	NetlinkSocket* netlink = netlink_lookup(fd);
	if (netlink != NULL) {
		TRACE("netlink getname(%d)\n", fd);
		int64 result = netlink_name_out(netlink, address, length, local);
		mutex_unlock(&sNetlinkLock);
		return result;
	}

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 userAddress = renguin_scratch_alloc(&scratch,
		sizeof(sockaddr_storage));
	socklen_t haikuLength = sizeof(sockaddr_storage);
	uint64 userLength = renguin_scratch_put(&scratch, &haikuLength,
		sizeof(haikuLength));
	if (userAddress == 0 || userLength == 0)
		return -LX_EFAULT;
	status_t status = function(fd, (sockaddr*)(addr_t)userAddress,
		(socklen_t*)(addr_t)userLength);
	if (status != B_OK)
		return renguin_encode(status);

	sockaddr_storage haiku;
	if (renguin_copy_in(&haikuLength, userLength, sizeof(haikuLength)) != B_OK
		|| renguin_copy_in(&haiku, userAddress,
			min_c(haikuLength, sizeof(haiku))) != B_OK) {
		return -LX_EFAULT;
	}
	haikuLength = min_c(haikuLength, sizeof(haiku));
	report_mapped(fd, haiku, haikuLength);
	return address_to_linux((sockaddr*)&haiku, haikuLength, address, length);
}


int64
renguin_sys_getsockname(int fd, uint64 address, uint64 length)
{
	return get_name(fd, address, length, &_user_getsockname, true);
}


int64
renguin_sys_getpeername(int fd, uint64 address, uint64 length)
{
	return get_name(fd, address, length, &_user_getpeername, false);
}


int64
renguin_sys_shutdown(int fd, int64 how)
{
	if (how < 0 || how > 2)
		return -LX_EINVAL;
	// batch 20 (LTP shutdown02): an IPv4 or IPv6 socket without a peer
	// that is not listening is ENOTCONN on Linux (inet_shutdown(), the
	// TCP_CLOSE state, UDP included); Haiku's call succeeds
	int family = socket_family(fd);
	if (family == AF_INET || family == AF_INET6) {
		renguin_scratch scratch;
		renguin_scratch_init(&scratch);
		sockaddr_storage peer;
		socklen_t peerLength = sizeof(peer);
		uint64 userPeer = renguin_scratch_alloc(&scratch, sizeof(peer));
		uint64 userLength = renguin_scratch_put(&scratch, &peerLength,
			sizeof(peerLength));
		int32 listening = 0;
		socklen_t listeningLength = sizeof(listening);
		if (userPeer != 0 && userLength != 0
			&& _user_getpeername(fd, (sockaddr*)(addr_t)userPeer,
				(socklen_t*)(addr_t)userLength) == ENOTCONN
			&& (socket_getsockopt_kernel(fd, SOL_SOCKET, SO_ACCEPTCONN,
				&listening, &listeningLength) != B_OK || listening == 0)) {
			return -LX_ENOTCONN;
		}
	}
	// SHUT_RD/WR/RDWR are 0/1/2 on both systems.
	return renguin_encode(_user_shutdown_socket(fd, (int)how));
}


/*!	Translates a Linux control message buffer for sendmsg() into a Haiku
	one in scratch space. Returns the Haiku buffer's user address (0 if
	there is none) and its length in \a _haikuLength.
*/
static int64
control_to_haiku(renguin_scratch* scratch, uint64 control,
	uint64 controlLength, uint64* _haikuControl, socklen_t* _haikuLength)
{
	*_haikuControl = 0;
	*_haikuLength = 0;
	if (control == 0 || controlLength == 0)
		return 0;
	if (controlLength > 16 * 1024)
		return -LX_ENOBUFS;

	uint8* linux = (uint8*)malloc(controlLength);
	// Haiku's headers are no larger than Linux's (both 16 bytes with the
	// data 8-byte aligned), but Linux lets the last message end unpadded
	// (libwayland sends msg_controllen = CMSG_LEN(n)), while Haiku's
	// messages take CMSG_SPACE(n) each: leave room for the padding.
	size_t haikuSize = controlLength + 8 * (controlLength / LX_CMSG_HDRLEN
		+ 1);
	uint8* haiku = (uint8*)malloc(haikuSize);
	if (linux == NULL || haiku == NULL) {
		free(linux);
		free(haiku);
		return -LX_ENOMEM;
	}
	MemoryDeleter linuxDeleter(linux), haikuDeleter(haiku);
	memset(haiku, 0, haikuSize);
	if (renguin_copy_in(linux, control, controlLength) != B_OK)
		return -LX_EFAULT;

	size_t in = 0, out = 0;
	while (in + LX_CMSG_HDRLEN <= controlLength) {
		const linux_cmsghdr* header = (const linux_cmsghdr*)(linux + in);
		if (header->cmsg_len < LX_CMSG_HDRLEN
			|| header->cmsg_len > controlLength - in) {
			return -LX_EINVAL;
		}
		size_t dataLength = header->cmsg_len - LX_CMSG_HDRLEN;
		const uint8* data = linux + in + LX_CMSG_HDRLEN;

		// (Haiku's SOL_SOCKET is -1, so "mapped" is a flag of its own)
		bool mapped = true;
		int level = 0, type = 0;
		if (header->cmsg_level == LX_SOL_SOCKET
			&& header->cmsg_type == LX_SCM_RIGHTS) {
			level = SOL_SOCKET;
			type = SCM_RIGHTS;
		} else if (header->cmsg_level == LX_SOL_SOCKET
			&& header->cmsg_type == LX_SCM_CREDENTIALS) {
			// batch 16 (review of PR 59): a sender's own credentials, as
			// Linux allows them without privileges: its own pid, and a
			// uid and gid it has (real, effective or saved). Others are
			// EPERM, also for root (Linux lets CAP_SYS_ADMIN and
			// CAP_SETUID send any; nothing here needs that). They are
			// not passed on: the unix module attaches the sender's
			// credentials itself when the receiver asked (SO_PASSCRED),
			// which are these same values.
			if (dataLength < sizeof(linux_ucred))
				return -LX_EINVAL;
			linux_ucred credentials;
			memcpy(&credentials, data, sizeof(credentials));
			// R2: IDs as the sender's user namespace sees them; one it
			// does not map is EINVAL (scm_check_creds())
			uint32 hostID;
			if (!renguin_host_uid(credentials.uid, &hostID)
				|| !renguin_host_gid(credentials.gid, &hostID)) {
				return -LX_EINVAL;
			}
			Team* team = thread_get_current_thread()->team;
			uint32 uids[] = { team->real_uid, team->effective_uid,
				team->saved_set_uid };
			uint32 gids[] = { team->real_gid, team->effective_gid,
				team->saved_set_gid };
			bool uidOK = false, gidOK = false;
			for (int i = 0; i < 3; i++) {
				uidOK |= credentials.uid == renguin_linux_id(uids[i]);
				gidOK |= credentials.gid == renguin_linux_gid(gids[i]);
			}
			// R4: the pid as the sender's PID namespace numbers it
			if (credentials.pid != renguin_pid_view(team->id) || !uidOK
				|| !gidOK)
				return -LX_EPERM;
			mapped = false;
		} else if (header->cmsg_level == LX_SOL_IP
			&& header->cmsg_type == LX_IP_TOS) {
			level = IPPROTO_IP;
			type = IP_TOS;
		} else if (header->cmsg_level == LX_SOL_IPV6
			&& header->cmsg_type == LX_IPV6_TCLASS) {
			level = IPPROTO_IPV6;
			type = IPV6_TCLASS;
		} else
			mapped = false;
		// Others (IP_PKTINFO for sending) are dropped: Haiku's stack has no
		// use for them; the defaults apply.

		if (mapped) {
			size_t space = CMSG_SPACE(dataLength);
			if (out + space > haikuSize)
				return -LX_ENOBUFS;
			cmsghdr* target = (cmsghdr*)(haiku + out);
			target->cmsg_len = CMSG_LEN(dataLength);
			target->cmsg_level = level;
			target->cmsg_type = type;
			memcpy(CMSG_DATA(target), data, dataLength);
			out += space;
		}
		in += LX_CMSG_ALIGN(header->cmsg_len);
	}

	if (out == 0)
		return 0;
	uint64 user = renguin_scratch_put(scratch, haiku, out);
	if (user == 0)
		return -LX_EFAULT;
	*_haikuControl = user;
	*_haikuLength = out;
	return 0;
}


/*!	Copies the control messages Haiku returned (\a haikuLength bytes at the
	scratch address \a haikuControl) into the Linux buffer; returns the
	Linux length and sets \a _truncated.
*/
static int64
control_to_linux(uint64 haikuControl, socklen_t haikuLength, uint64 control,
	uint64 controlLength, bool* _truncated, bool fromKernel = false)
{
	*_truncated = false;
	if (haikuLength == 0 || haikuControl == 0)
		return 0;

	uint8* haiku = (uint8*)malloc(haikuLength);
	uint8* linux = (uint8*)malloc(controlLength);
	if (haiku == NULL || linux == NULL) {
		free(haiku);
		free(linux);
		return -LX_ENOMEM;
	}
	MemoryDeleter haikuDeleter(haiku), linuxDeleter(linux);
	memset(linux, 0, controlLength);
	if (renguin_copy_in(haiku, haikuControl, haikuLength) != B_OK)
		return -LX_EFAULT;

	size_t in = 0, out = 0;
	while (in + sizeof(cmsghdr) <= haikuLength) {
		const cmsghdr* header = (const cmsghdr*)(haiku + in);
		if (header->cmsg_len < CMSG_LEN(0)
			|| header->cmsg_len > haikuLength - in) {
			break;
		}
		size_t dataLength = header->cmsg_len - CMSG_LEN(0);
		const uint8* data = (const uint8*)CMSG_DATA(header);
		linux_ucred credentials;

		int level = header->cmsg_level, type = header->cmsg_type;
		if (level == SOL_SOCKET) {
			level = LX_SOL_SOCKET;
			if (type == SCM_RIGHTS)
				type = LX_SCM_RIGHTS;
			else if (type == SCM_CREDENTIALS_PRIVATE
				&& dataLength == sizeof(linux_ucred)) {
				// batch 16: the sender's credentials (SO_PASSCRED, the
				// unix module's SCM_CREDENTIALS_PRIVATE); the ids as this
				// Linux program sees them
				type = LX_SCM_CREDENTIALS;
				memcpy(&credentials, data, sizeof(credentials));
				if (fromKernel) {
					// fix/udev-chromium-root: a netlink message is the
					// kernel's (uid 0, gid 0, pid 0 on Linux), not Renga's
					// user's, whom a normal-user team sees as 1000
					renguin_team* team = renguin_current_team();
					credentials.uid = renguin_kernel_id_view(team, false);
					credentials.gid = renguin_kernel_id_view(team, true);
					credentials.pid = 0;
				} else {
					credentials.uid = renguin_linux_id(credentials.uid);
					credentials.gid = renguin_linux_gid(credentials.gid);
					// R4: the pid as the receiver's PID namespace numbers
					// it
					credentials.pid = renguin_pid_view(credentials.pid);
				}
				data = (const uint8*)&credentials;
			} else if (type == SCM_TIMESTAMP)
				type = LX_SO_TIMESTAMP;
					// Linux's SCM_TIMESTAMP is SO_TIMESTAMP; struct
					// timeval has the same layout on x86_64
		} else if (level == IPPROTO_IP) {
			if (type == IP_TOS || type == IP_RECVTOS)
				type = LX_IP_TOS;
			else if (type == IP_PKTINFO)
				type = LX_IP_PKTINFO;
			else if (type == IP_TTL)
				type = LX_IP_TTL;
		} else if (level == IPPROTO_IPV6) {
			if (type == IPV6_TCLASS || type == IPV6_RECVTCLASS)
				type = LX_IPV6_TCLASS;
			else if (type == IPV6_PKTINFO)
				type = LX_IPV6_PKTINFO;
			else if (type == IPV6_HOPLIMIT)
				type = LX_IPV6_HOPLIMIT;
		}

		size_t space = LX_CMSG_ALIGN(LX_CMSG_HDRLEN + dataLength);
		if (out + LX_CMSG_HDRLEN + dataLength > controlLength) {
			*_truncated = true;
			if (type == LX_SCM_RIGHTS && level == LX_SOL_SOCKET) {
				// Linux closes descriptors that do not fit.
				for (size_t i = 0; i + sizeof(int) <= dataLength;
						i += sizeof(int)) {
					_user_close(*(const int*)(data + i));
				}
			}
			in += CMSG_ALIGN(header->cmsg_len);
			continue;
		}
		linux_cmsghdr* target = (linux_cmsghdr*)(linux + out);
		target->cmsg_len = LX_CMSG_HDRLEN + dataLength;
		target->cmsg_level = level;
		target->cmsg_type = type;
		memcpy(linux + out + LX_CMSG_HDRLEN, data, dataLength);
		out += min_c(space, controlLength - out);
		in += CMSG_ALIGN(header->cmsg_len);
	}

	if (out > 0 && renguin_copy_out(control, linux, out) != B_OK)
		return -LX_EFAULT;
	return out;
}


/*!	fix/scratch-window-hardening: a program's message names memory in the
	kernel-only window (its name, control data, iovec array or a buffer of
	it): EFAULT. The kernel reads the iovec array and fills the buffers
	itself, during a call that uses scratch space.
	PR #102 review, finding 2: the array is read once, checked, and put
	into \a scratch (at most IOV_MAX entries, 16 KiB); msg_iov points at
	that copy, so that another thread cannot change an entry between the
	check and the kernel's read. do_sendmsg()/do_recvmsg() continue below
	it in the same scratch space.
*/
static int64
prepare_message(linux_msghdr& message, renguin_scratch* scratch)
{
	if ((message.msg_name != 0
			&& renguin_in_scratch_window(message.msg_name,
				message.msg_namelen))
		|| (message.msg_control != 0
			&& renguin_in_scratch_window(message.msg_control,
				message.msg_controllen))) {
		return -LX_EFAULT;
	}
	if (message.msg_iovlen == 0 || message.msg_iovlen > IOV_MAX)
		return 0;		// none, or EMSGSIZE from do_sendmsg()/do_recvmsg()
	const size_t size = message.msg_iovlen * sizeof(linux_iovec);
	if (renguin_in_scratch_window(message.msg_iov, size))
		return -LX_EFAULT;
	linux_iovec* vectors = (linux_iovec*)malloc(size);
	if (vectors == NULL)
		return -LX_ENOMEM;
	MemoryDeleter vectorsDeleter(vectors);
	if (renguin_copy_in(vectors, message.msg_iov, size) != B_OK)
		return -LX_EFAULT;
	for (uint64 i = 0; i < message.msg_iovlen; i++) {
		if (vectors[i].iov_len != 0
			&& renguin_in_scratch_window(vectors[i].iov_base,
				vectors[i].iov_len)) {
			return -LX_EFAULT;
		}
	}
	uint64 copy = renguin_scratch_put(scratch, vectors, size);
	if (copy == 0)
		return -LX_EFAULT;
	message.msg_iov = copy;
	return 0;
}


static int64
do_sendmsg(int fd, const linux_msghdr& message, uint64 flags,
	renguin_scratch* callerScratch)
{
	NetlinkSocket* netlink = netlink_lookup(fd);
	if (netlink != NULL) {
		uint8* buffer = (uint8*)malloc(16 * 1024);
		int64 result;
		if (buffer == NULL)
			result = -LX_ENOMEM;
		else {
			ssize_t length = gather_iovecs(message.msg_iov,
				message.msg_iovlen, buffer, 16 * 1024);
			if (length < 0)
				result = length;
			else {
				if (netlink->portID == 0) {
					netlink->portID
						= renguin_netlink_own_port();
				}
				netlink_handle(netlink, buffer, length);
				result = length;
			}
			free(buffer);
		}
		mutex_unlock(&sNetlinkLock);
		return result;
	}

	if (message.msg_iovlen > IOV_MAX)
		return -LX_EMSGSIZE;

	// Scratch space continues below the caller's (sendmmsg() keeps none).
	renguin_scratch localScratch;
	if (callerScratch == NULL)
		renguin_scratch_init(&localScratch);
	renguin_scratch& scratch = callerScratch != NULL
		? *callerScratch : localScratch;

	sockaddr_storage address;
	socklen_t addressLength = 0;
	uint64 userAddress = 0;
	if (message.msg_name != 0 && message.msg_namelen != 0) {
		int64 result = address_from_linux(message.msg_name,
			message.msg_namelen, &address, &addressLength, false);
		if (result != 0)
			return result;
		result = prepare_mapped(fd, address, addressLength);
		if (result != 0)
			return result;
		// R5: loopback ports are the network namespace's own
		result = netns_loopback_check(fd, address);
		if (result != 0)
			return result;
		userAddress = renguin_scratch_put(&scratch, &address, addressLength);
		if (userAddress == 0)
			return -LX_EFAULT;
	}

	uint64 control;
	socklen_t controlLength;
	int64 result = control_to_haiku(&scratch, message.msg_control,
		message.msg_controllen, &control, &controlLength);
	if (result != 0)
		return result;

	if (renguin_netns_active() && addressLength != 0) {
		// R4 PR B review, findings 1 and 2: loopback as the local address,
		// and the checked destination, the iovec array and the control
		// data from kernel memory
		result = netns_bind_unbound(fd);
		if (result != 0)
			return result;
		iovec* vecs = NULL;
		MemoryDeleter vecsDeleter;
		if (message.msg_iovlen > 0) {
			vecs = (iovec*)malloc(sizeof(iovec) * message.msg_iovlen);
			if (vecs == NULL)
				return -LX_ENOMEM;
			vecsDeleter.SetTo(vecs);
			if (get_iovecs_from_user((const iovec*)(addr_t)message.msg_iov,
					message.msg_iovlen, vecs) != B_OK) {
				return -LX_EFAULT;
			}
		}
		void* kernelControl = NULL;
		MemoryDeleter controlDeleter;
		if (control != 0 && controlLength > 0) {
			kernelControl = malloc(controlLength);
			if (kernelControl == NULL)
				return -LX_ENOMEM;
			controlDeleter.SetTo(kernelControl);
			if (user_memcpy(kernelControl, (void*)(addr_t)control,
					controlLength) != B_OK) {
				return -LX_EFAULT;
			}
		}
		msghdr kernelMessage;
		memset(&kernelMessage, 0, sizeof(kernelMessage));
		kernelMessage.msg_name = &address;
		kernelMessage.msg_namelen = addressLength;
		kernelMessage.msg_iov = vecs;
		kernelMessage.msg_iovlen = (int)message.msg_iovlen;
		kernelMessage.msg_control = kernelControl;
		kernelMessage.msg_controllen = kernelControl != NULL ? controlLength : 0;
		ssize_t sent = socket_sendmsg_kernel(fd, &kernelMessage,
			msg_flags_to_haiku(flags));
		return sent == B_TIMED_OUT ? -LX_EAGAIN : renguin_encode(sent);
	}

	msghdr haiku;
	memset(&haiku, 0, sizeof(haiku));
	haiku.msg_name = (void*)(addr_t)userAddress;
	haiku.msg_namelen = addressLength;
	// struct iovec is the same on both systems.
	haiku.msg_iov = (iovec*)(addr_t)message.msg_iov;
	haiku.msg_iovlen = (int)message.msg_iovlen;
	haiku.msg_control = (void*)(addr_t)control;
	haiku.msg_controllen = controlLength;
	uint64 userMessage = renguin_scratch_put(&scratch, &haiku, sizeof(haiku));
	if (userMessage == 0)
		return -LX_EFAULT;

	ssize_t sent = _user_sendmsg(fd, (msghdr*)(addr_t)userMessage,
		msg_flags_to_haiku(flags));
	TRACE("sendmsg(%d, control %d) -> %zd\n", fd, (int)controlLength, sent);
	// SO_SNDTIMEO: Linux reports EAGAIN when the timeout passes.
	return sent == B_TIMED_OUT ? -LX_EAGAIN : renguin_encode(sent);
}


static int64
do_recvmsg(int fd, uint64 userLinuxMessage, linux_msghdr& message,
	uint64 flags, renguin_scratch* callerScratch)
{
	NetlinkSocket* netlink = netlink_lookup(fd);
	bool isNetlink = netlink != NULL;
	if (isNetlink)
		mutex_unlock(&sNetlinkLock);

	if (message.msg_iovlen > IOV_MAX)
		return -LX_EMSGSIZE;

	// batch 20 (LTP recvmsg01): MSG_CMSG_COMPAT is the kernel's own flag
	// (EINVAL from a program, as __sys_recvmsg() says; flags -1 carry it).
	// MSG_ERRQUEUE reads the socket's error queue, which Renguin never
	// fills: EAGAIN, Linux's answer for an empty queue. The flag used to be
	// dropped, so the call consumed ordinary data instead.
	if ((flags & LX_MSG_CMSG_COMPAT) != 0)
		return -LX_EINVAL;
	if ((flags & LX_MSG_ERRQUEUE) != 0 && !isNetlink)
		return -LX_EAGAIN;

	// Scratch space continues below the caller's: recvfrom() keeps its
	// iovec and message there.
	renguin_scratch localScratch;
	if (callerScratch == NULL)
		renguin_scratch_init(&localScratch);
	renguin_scratch& scratch = callerScratch != NULL
		? *callerScratch : localScratch;

	uint64 userAddress = 0;
	socklen_t addressRoom = sizeof(sockaddr_storage);
	if (message.msg_name != 0 && !isNetlink) {
		userAddress = renguin_scratch_alloc(&scratch, addressRoom);
		if (userAddress == 0)
			return -LX_EFAULT;
	}
	uint64 control = 0;
	size_t controlRoom = 0;
	if (message.msg_control != 0 && message.msg_controllen > 0) {
		controlRoom = min_c(message.msg_controllen, 16 * 1024);
		control = renguin_scratch_alloc(&scratch, controlRoom);
		if (control == 0)
			return -LX_EFAULT;
	}

	msghdr haiku;
	memset(&haiku, 0, sizeof(haiku));
	haiku.msg_name = (void*)(addr_t)userAddress;
	haiku.msg_namelen = userAddress != 0 ? addressRoom : 0;
	haiku.msg_iov = (iovec*)(addr_t)message.msg_iov;
	haiku.msg_iovlen = (int)message.msg_iovlen;
	haiku.msg_control = (void*)(addr_t)control;
	haiku.msg_controllen = controlRoom;
	uint64 userMessage = renguin_scratch_put(&scratch, &haiku, sizeof(haiku));
	if (userMessage == 0)
		return -LX_EFAULT;

	ssize_t received = _user_recvmsg(fd, (msghdr*)(addr_t)userMessage,
		msg_flags_to_haiku(flags));
	TRACE("recvmsg(%d) -> %zd, control %d of %zu\n", fd, received,
		received >= 0 && renguin_copy_in(&haiku, userMessage, sizeof(haiku))
			== B_OK ? (int)haiku.msg_controllen : -1, controlRoom);
	if (received < 0) {
		// batch 20 (LTP recvmsg01): MSG_OOB without urgent data is EINVAL
		// on Linux's TCP (tcp_recv_urg()); Haiku's TCP has no out-of-band
		// receive and answers EOPNOTSUPP
		if ((flags & LX_MSG_OOB) != 0
			&& renguin_encode(received) == -LX_EOPNOTSUPP
			&& socket_type_of(fd) == SOCK_STREAM) {
			int family = socket_family(fd);
			if (family == AF_INET || family == AF_INET6)
				return -LX_EINVAL;
		}
		// SO_RCVTIMEO: Linux reports EAGAIN when the timeout passes.
		int64 result = received == B_TIMED_OUT ? -LX_EAGAIN
			: renguin_encode(received);
		if (result == -LX_EINTR)
			renguin_set_restart(RENGUIN_RESTART_SYS, NULL);
		return result;
	}

	if (renguin_copy_in(&haiku, userMessage, sizeof(haiku)) != B_OK)
		return -LX_EFAULT;

	// The source address.
	if (message.msg_name != 0) {
		if (isNetlink) {
			linux_sockaddr_nl kernel;
			memset(&kernel, 0, sizeof(kernel));
			kernel.nl_family = LX_AF_NETLINK;
			// R8: a uevent comes from the kernel (port 0) to a group:
			// libudev-zero and systemd's libudev drop messages that name
			// none. A socket in several groups is told the lowest one.
			NetlinkSocket* socket = netlink_lookup(fd);
			if (socket != NULL) {
				if (socket->protocol == LX_NETLINK_KOBJECT_UEVENT)
					kernel.nl_groups = socket->groups & (~socket->groups + 1);
				mutex_unlock(&sNetlinkLock);
			}
			uint32 copy = min_c(message.msg_namelen, sizeof(kernel));
			if (renguin_copy_out(message.msg_name, &kernel, copy) != B_OK)
				return -LX_EFAULT;
			message.msg_namelen = sizeof(kernel);
		} else if (haiku.msg_namelen == 0) {
			message.msg_namelen = 0;
		} else {
			sockaddr_storage address;
			socklen_t length = min_c(haiku.msg_namelen, sizeof(address));
			if (renguin_copy_in(&address, userAddress, length) != B_OK)
				return -LX_EFAULT;
			report_mapped(fd, address, length);
			uint64 lengthCell = renguin_scratch_put(&scratch,
				&message.msg_namelen, sizeof(uint32));
			if (lengthCell == 0)
				return -LX_EFAULT;
			int64 result = address_to_linux((sockaddr*)&address, length,
				message.msg_name, lengthCell);
			if (result != 0)
				return result;
			if (renguin_copy_in(&message.msg_namelen, lengthCell,
					sizeof(uint32)) != B_OK) {
				return -LX_EFAULT;
			}
		}
	}

	bool truncated = false;
	int64 controlLength = 0;
	if (control != 0) {
		controlLength = control_to_linux(control, haiku.msg_controllen,
			message.msg_control, message.msg_controllen, &truncated,
			isNetlink);
		if (controlLength < 0)
			return controlLength;
	}
	message.msg_controllen = controlLength;
	message.msg_flags = msg_flags_from_haiku(haiku.msg_flags)
		| (truncated ? LX_MSG_CTRUNC : 0);

	// Write back the fields recvmsg() changes.
	if (renguin_copy_out(userLinuxMessage + offsetof(linux_msghdr,
				msg_namelen), &message.msg_namelen, sizeof(uint32)) != B_OK
		|| renguin_copy_out(userLinuxMessage + offsetof(linux_msghdr,
				msg_controllen), &message.msg_controllen, sizeof(uint64))
			!= B_OK
		|| renguin_copy_out(userLinuxMessage + offsetof(linux_msghdr,
				msg_flags), &message.msg_flags, sizeof(uint32)) != B_OK) {
		return -LX_EFAULT;
	}
	return received;
}


int64
renguin_sys_sendmsg(int fd, uint64 userMessage, uint64 flags)
{
	linux_msghdr message;
	if (renguin_copy_in(&message, userMessage, sizeof(message)) != B_OK)
		return -LX_EFAULT;
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	int64 windowError = prepare_message(message, &scratch);
	if (windowError != 0)
		return windowError;
	return do_sendmsg(fd, message, flags, &scratch);
}


int64
renguin_sys_recvmsg(int fd, uint64 userMessage, uint64 flags)
{
	linux_msghdr message;
	if (renguin_copy_in(&message, userMessage, sizeof(message)) != B_OK)
		return -LX_EFAULT;
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	int64 windowError = prepare_message(message, &scratch);
	if (windowError != 0)
		return windowError;
	return do_recvmsg(fd, userMessage, message, flags, &scratch);
}


int64
renguin_sys_sendto(int fd, uint64 buffer, uint64 length, uint64 flags,
	uint64 address, uint64 addressLength)
{
	NetlinkSocket* netlink = netlink_lookup(fd);
	if (netlink != NULL) {
		int64 result = netlink_send(netlink, buffer, length);
		mutex_unlock(&sNetlinkLock);
		return result;
	}

	// batch 20 (LTP sendto01): Linux's TCP ignores the destination of
	// sendto() (tcp_sendmsg() never reads msg_name); Haiku refuses one on
	// a connected socket with EISCONN
	int32 type = socket_type_of(fd);
	int family = type != 0 ? socket_family(fd) : -1;
	const bool inetStream = type == SOCK_STREAM
		&& (family == AF_INET || family == AF_INET6);
	// UDP has no out-of-band data (udp_sendmsg(): EOPNOTSUPP)
	if (type == SOCK_DGRAM && (family == AF_INET || family == AF_INET6)
		&& (flags & LX_MSG_OOB) != 0) {
		return -LX_EOPNOTSUPP;
	}
	if (inetStream && address != 0 && addressLength != 0) {
		// the address is still copied and checked first (sys_sendto()'s
		// move_addr_to_kernel(): EFAULT, EINVAL)
		sockaddr_storage ignored;
		socklen_t ignoredLength;
		int64 check = address_from_linux(address, addressLength, &ignored,
			&ignoredLength, false);
		if (check != 0)
			return check;
		address = 0;
	}

	if (address == 0 || addressLength == 0) {
		ssize_t sent = _user_send(fd, (const void*)(addr_t)buffer, length,
			msg_flags_to_haiku(flags));
		if ((sent == ENOTCONN || sent == EDESTADDRREQ) && inetStream) {
			// Linux: EPIPE, with SIGPIPE unless MSG_NOSIGNAL, on a TCP
			// socket that is not connected (sk_stream_wait_connect());
			// Haiku says ENOTCONN, as POSIX does, or EDESTADDRREQ
			if ((flags & LX_MSG_NOSIGNAL) == 0)
				send_signal(thread_get_current_thread()->id, SIGPIPE);
			return renguin_encode(EPIPE);
		}
		return sent == B_TIMED_OUT ? -LX_EAGAIN : renguin_encode(sent);
	}

	sockaddr_storage haiku;
	socklen_t haikuLength;
	int64 result = address_from_linux(address, addressLength, &haiku,
		&haikuLength, false);
	if (result != 0)
		return result;
	if (type == SOCK_DGRAM && (family == AF_INET || family == AF_INET6)) {
		// batch 20 (LTP sendto01): a connected datagram socket may name its
		// own peer on Linux; Haiku answers EISCONN for any address. Sent
		// without the address when it is the peer's. (Another destination
		// on a connected socket stays EISCONN: Linux sends there.)
		renguin_scratch scratch;
		renguin_scratch_init(&scratch);
		sockaddr_storage peer;
		socklen_t peerLength = sizeof(peer);
		// an unspecified destination is loopback, as Haiku's connect()
		// made it (and as Linux sends it)
		sockaddr_storage destination = haiku;
		if (destination.ss_family == AF_INET
			&& ((sockaddr_in&)destination).sin_addr.s_addr == INADDR_ANY) {
			((sockaddr_in&)destination).sin_addr.s_addr
				= htonl(INADDR_LOOPBACK);
		} else if (destination.ss_family == AF_INET6) {
			// (IN6_IS_ADDR_UNSPECIFIED() needs libroot's in6addr_any)
			const in6_addr unspecified = {};
			const in6_addr loopback = IN6ADDR_LOOPBACK_INIT;
			if (memcmp(&((sockaddr_in6&)destination).sin6_addr, &unspecified,
					sizeof(in6_addr)) == 0) {
				((sockaddr_in6&)destination).sin6_addr = loopback;
			}
		}
		uint64 userPeer = renguin_scratch_alloc(&scratch, sizeof(peer));
		uint64 userLength = renguin_scratch_put(&scratch, &peerLength,
			sizeof(peerLength));
		if (userPeer != 0 && userLength != 0
			&& _user_getpeername(fd, (sockaddr*)(addr_t)userPeer,
				(socklen_t*)(addr_t)userLength) == B_OK
			&& renguin_copy_in(&peer, userPeer, sizeof(peer)) == B_OK
			&& peer.ss_family == destination.ss_family
			&& ((destination.ss_family == AF_INET
					&& ((sockaddr_in&)peer).sin_port
						== ((sockaddr_in&)destination).sin_port
					&& ((sockaddr_in&)peer).sin_addr.s_addr
						== ((sockaddr_in&)destination).sin_addr.s_addr)
				|| (destination.ss_family == AF_INET6
					&& ((sockaddr_in6&)peer).sin6_port
						== ((sockaddr_in6&)destination).sin6_port
					&& memcmp(&((sockaddr_in6&)peer).sin6_addr,
						&((sockaddr_in6&)destination).sin6_addr,
						sizeof(in6_addr)) == 0))) {
			ssize_t sent = _user_send(fd, (const void*)(addr_t)buffer, length,
				msg_flags_to_haiku(flags));
			return sent == B_TIMED_OUT ? -LX_EAGAIN : renguin_encode(sent);
		}
	}
	result = prepare_mapped(fd, haiku, haikuLength);
	if (result != 0)
		return result;
	// R5: loopback ports are the network namespace's own
	result = netns_loopback_check(fd, haiku);
	if (result != 0)
		return result;
	if (renguin_netns_active()) {
		// R4 PR B review, findings 1 and 2
		result = netns_bind_unbound(fd);
		if (result != 0)
			return result;
		ssize_t sent = socket_sendto_kernel(fd, (const void*)(addr_t)buffer,
			length, msg_flags_to_haiku(flags), (sockaddr*)&haiku,
			haikuLength);
		return sent == B_TIMED_OUT ? -LX_EAGAIN : renguin_encode(sent);
	}
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 user = renguin_scratch_put(&scratch, &haiku, haikuLength);
	if (user == 0)
		return -LX_EFAULT;
	return renguin_encode(_user_sendto(fd, (const void*)(addr_t)buffer,
		length, msg_flags_to_haiku(flags), (sockaddr*)(addr_t)user,
		haikuLength));
}


int64
renguin_sys_recvfrom(int fd, uint64 buffer, uint64 length, uint64 flags,
	uint64 address, uint64 addressLength)
{
	// One path for all: a recvmsg() with a single iovec in scratch space.
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	linux_iovec iovec = { buffer, length };
	uint64 userIovec = renguin_scratch_put(&scratch, &iovec, sizeof(iovec));
	if (userIovec == 0)
		return -LX_EFAULT;

	linux_msghdr message;
	memset(&message, 0, sizeof(message));
	message.msg_iov = userIovec;
	message.msg_iovlen = 1;
	if (address != 0 && addressLength != 0) {
		uint32 room;
		if (renguin_copy_in(&room, addressLength, sizeof(room)) != B_OK)
			return -LX_EFAULT;
		if ((int32)room < 0)
			return -LX_EINVAL;
		message.msg_name = address;
		message.msg_namelen = room;
	}
	uint64 userMessage = renguin_scratch_put(&scratch, &message,
		sizeof(message));
	if (userMessage == 0)
		return -LX_EFAULT;
	int64 result = do_recvmsg(fd, userMessage, message, flags, &scratch);
	if (result >= 0 && message.msg_name != 0) {
		if (renguin_copy_out(addressLength, &message.msg_namelen,
				sizeof(uint32)) != B_OK) {
			return -LX_EFAULT;
		}
	}
	return result;
}


int64
renguin_sys_sendmmsg(int fd, uint64 vector, uint64 count, uint64 flags)
{
	if (count > 1024)
		count = 1024;
	uint64 sent = 0;
	for (; sent < count; sent++) {
		uint64 entry = vector + sent * sizeof(linux_mmsghdr);
		linux_msghdr message;
		if (renguin_copy_in(&message, entry, sizeof(message)) != B_OK)
			return sent > 0 ? (int64)sent : -LX_EFAULT;
		renguin_scratch scratch;
		renguin_scratch_init(&scratch);
		int64 result = prepare_message(message, &scratch);
		if (result == 0)
			result = do_sendmsg(fd, message, flags, &scratch);
		if (result < 0)
			return sent > 0 ? (int64)sent : result;
		uint32 length = (uint32)result;
		if (renguin_copy_out(entry + offsetof(linux_mmsghdr, msg_len),
				&length, sizeof(length)) != B_OK) {
			return sent > 0 ? (int64)sent : -LX_EFAULT;
		}
	}
	return sent;
}


int64
renguin_sys_recvmmsg(int fd, uint64 vector, uint64 count, uint64 flags,
	uint64 timeout)
{
	// The timeout is checked between messages only, as on Linux.
	bigtime_t deadline = B_INFINITE_TIMEOUT;
	if (timeout != 0) {
		int64 spec[2];
		if (renguin_copy_in(spec, timeout, sizeof(spec)) != B_OK)
			return -LX_EFAULT;
		deadline = system_time() + spec[0] * 1000000 + spec[1] / 1000;
	}
	if (count > 1024)
		count = 1024;
	uint64 received = 0;
	for (; received < count; received++) {
		uint64 entry = vector + received * sizeof(linux_mmsghdr);
		linux_msghdr message;
		if (renguin_copy_in(&message, entry, sizeof(message)) != B_OK)
			return received > 0 ? (int64)received : -LX_EFAULT;
		uint64 messageFlags = flags & ~(uint64)LX_MSG_WAITFORONE;
		if (received > 0 && (flags & LX_MSG_WAITFORONE) != 0)
			messageFlags |= LX_MSG_DONTWAIT;
		renguin_scratch scratch;
		renguin_scratch_init(&scratch);
		int64 result = prepare_message(message, &scratch);
		if (result == 0) {
			result = do_recvmsg(fd, entry, message, messageFlags,
				&scratch);
		}
		if (result < 0)
			return received > 0 ? (int64)received : result;
		uint32 length = (uint32)result;
		if (renguin_copy_out(entry + offsetof(linux_mmsghdr, msg_len),
				&length, sizeof(length)) != B_OK) {
			return received > 0 ? (int64)received : -LX_EFAULT;
		}
		if (system_time() >= deadline) {
			received++;
			break;
		}
	}
	return received;
}


// #pragma mark - socket options


/*!	Maps a Linux level/option pair to Haiku's. Returns false for options
	Haiku does not have. \a _accept is set for options that are accepted and
	ignored (performance hints Haiku's stack has no use for), and \a _int
	tells whether the value is an int (all mapped options but SO_LINGER,
	SO_RCVTIMEO/SNDTIMEO, SO_PEERCRED, SO_BINDTODEVICE and the membership
	structures).
*/
static bool
option_to_haiku(int64 level, int64 option, int* _level, int* _option,
	bool* _accept)
{
	*_accept = false;
	switch (level) {
		case LX_SOL_SOCKET:
			*_level = SOL_SOCKET;
			switch (option) {
				case LX_SO_DEBUG:		*_option = SO_DEBUG; return true;
				case LX_SO_REUSEADDR:	*_option = SO_REUSEADDR; return true;
				case LX_SO_TYPE:		*_option = SO_TYPE; return true;
				case LX_SO_ERROR:		*_option = SO_ERROR; return true;
				case LX_SO_DONTROUTE:	*_option = SO_DONTROUTE; return true;
				case LX_SO_BROADCAST:	*_option = SO_BROADCAST; return true;
				case LX_SO_SNDBUF:
				case LX_SO_SNDBUFFORCE:	*_option = SO_SNDBUF; return true;
				case LX_SO_RCVBUF:
				case LX_SO_RCVBUFFORCE:	*_option = SO_RCVBUF; return true;
				case LX_SO_KEEPALIVE:	*_option = SO_KEEPALIVE; return true;
				case LX_SO_OOBINLINE:	*_option = SO_OOBINLINE; return true;
				case LX_SO_LINGER:		*_option = SO_LINGER; return true;
				case LX_SO_REUSEPORT:	*_option = SO_REUSEPORT; return true;
				case LX_SO_PEERCRED:	*_option = SO_PEERCRED; return true;
				case LX_SO_RCVLOWAT:	*_option = SO_RCVLOWAT; return true;
				case LX_SO_SNDLOWAT:	*_option = SO_SNDLOWAT; return true;
				case LX_SO_RCVTIMEO:	*_option = SO_RCVTIMEO; return true;
				case LX_SO_SNDTIMEO:	*_option = SO_SNDTIMEO; return true;
				case LX_SO_ACCEPTCONN:	*_option = SO_ACCEPTCONN; return true;
				case LX_SO_TIMESTAMP:	*_option = SO_TIMESTAMP; return true;
				case LX_SO_PRIORITY:
				case LX_SO_PASSCRED:
				case LX_SO_PASSSEC:
				case LX_SO_MARK:
				case LX_SO_RXQ_OVFL:
				case LX_SO_BUSY_POLL:
				case LX_SO_INCOMING_CPU:
				case LX_SO_NO_CHECK:
					*_accept = true;
					return false;
			}
			return false;

		case LX_SOL_IP:
			*_level = IPPROTO_IP;
			switch (option) {
				case LX_IP_TOS:			*_option = IP_TOS; return true;
				case LX_IP_TTL:			*_option = IP_TTL; return true;
				case LX_IP_HDRINCL:		*_option = IP_HDRINCL; return true;
				case LX_IP_PKTINFO:		*_option = IP_PKTINFO; return true;
				case LX_IP_RECVTOS:		*_option = IP_RECVTOS; return true;
				case LX_IP_MTU_DISCOVER: *_option = IP_MTU_DISCOVER; return true;
				case LX_IP_MULTICAST_IF: *_option = IP_MULTICAST_IF; return true;
				case LX_IP_MULTICAST_TTL:
					*_option = IP_MULTICAST_TTL;
					return true;
				case LX_IP_MULTICAST_LOOP:
					*_option = IP_MULTICAST_LOOP;
					return true;
				case LX_IP_ADD_MEMBERSHIP:
					*_option = IP_ADD_MEMBERSHIP;
					return true;
				case LX_IP_DROP_MEMBERSHIP:
					*_option = IP_DROP_MEMBERSHIP;
					return true;
				case LX_IP_RECVERR:
				case LX_IP_RECVTTL:
				case LX_IP_FREEBIND:
					*_accept = true;
					return false;
			}
			return false;

		case LX_SOL_IPV6:
			*_level = IPPROTO_IPV6;
			switch (option) {
				case LX_IPV6_UNICAST_HOPS:
					*_option = IPV6_UNICAST_HOPS;
					return true;
				case LX_IPV6_MULTICAST_IF:
					*_option = IPV6_MULTICAST_IF;
					return true;
				case LX_IPV6_MULTICAST_HOPS:
					*_option = IPV6_MULTICAST_HOPS;
					return true;
				case LX_IPV6_MULTICAST_LOOP:
					*_option = IPV6_MULTICAST_LOOP;
					return true;
				case LX_IPV6_JOIN_GROUP:
					*_option = IPV6_JOIN_GROUP;
					return true;
				case LX_IPV6_LEAVE_GROUP:
					*_option = IPV6_LEAVE_GROUP;
					return true;
				case LX_IPV6_V6ONLY:	*_option = IPV6_V6ONLY; return true;
				case LX_IPV6_RECVPKTINFO:
					*_option = IPV6_RECVPKTINFO;
					return true;
				case LX_IPV6_PKTINFO:	*_option = IPV6_PKTINFO; return true;
				case LX_IPV6_RECVHOPLIMIT:
					*_option = IPV6_RECVHOPLIMIT;
					return true;
				case LX_IPV6_HOPLIMIT:	*_option = IPV6_HOPLIMIT; return true;
				case LX_IPV6_RECVTCLASS:
					*_option = IPV6_RECVTCLASS;
					return true;
				case LX_IPV6_TCLASS:	*_option = IPV6_TCLASS; return true;
				case LX_IPV6_DONTFRAG:	*_option = IPV6_DONTFRAG; return true;
				case LX_IPV6_MTU_DISCOVER:
					*_option = IPV6_MTU_DISCOVER;
					return true;
				case LX_IPV6_RECVERR:
					*_accept = true;
					return false;
			}
			return false;

		case LX_SOL_TCP:
			*_level = IPPROTO_TCP;
			switch (option) {
				case LX_TCP_NODELAY:	*_option = TCP_NODELAY; return true;
				case LX_TCP_MAXSEG:		*_option = TCP_MAXSEG; return true;
				case LX_TCP_CORK:		*_option = TCP_NOPUSH; return true;
				case LX_TCP_KEEPIDLE:	*_option = TCP_KEEPIDLE; return true;
				case LX_TCP_KEEPINTVL:	*_option = TCP_KEEPINTVL; return true;
				case LX_TCP_KEEPCNT:	*_option = TCP_KEEPCNT; return true;
				case LX_TCP_QUICKACK:
				case LX_TCP_USER_TIMEOUT:
				case LX_TCP_DEFER_ACCEPT:
				case LX_TCP_SYNCNT:
				case LX_TCP_LINGER2:
				case LX_TCP_WINDOW_CLAMP:
					*_accept = true;
					return false;
			}
			return false;

		case LX_SOL_UDP:
			// UDP_CORK, UDP_SEGMENT, UDP_GRO: hints.
			*_accept = true;
			return false;
	}
	return false;
}


static int
socket_family(int fd)
{
	sockaddr_storage address;
	socklen_t length = sizeof(address);
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 userAddress = renguin_scratch_alloc(&scratch, sizeof(address));
	uint64 userLength = renguin_scratch_put(&scratch, &length,
		sizeof(length));
	if (userAddress == 0 || userLength == 0)
		return -1;
	if (_user_getsockname(fd, (sockaddr*)(addr_t)userAddress,
			(socklen_t*)(addr_t)userLength) != B_OK) {
		return -1;
	}
	if (renguin_copy_in(&address, userAddress, 2) != B_OK)
		return -1;
	return address.ss_family;
}


/*!	Batch 20 (LTP getsockopt01, setsockopt01): whether a protocol level
	fits the socket. Linux hands an option to the socket's own protocol:
	TCP's level on a stream socket, UDP's on a datagram socket, IPv6's on
	an AF_INET6 one; any other level falls through to IP's handler, which
	refuses it (getsockopt() EOPNOTSUPP, setsockopt() ENOPROTOOPT). Only
	those three levels are checked; the rest is option_to_haiku()'s.
*/
static bool
level_fits_socket(int fd, int64 level)
{
	if (level != IPPROTO_TCP && level != IPPROTO_UDP && level != 41)
		return true;
	int32 type = socket_type_of(fd);
	if (type == 0)
		return true;
			// not a socket: the call itself answers
	int family = socket_family(fd);
	if (family != AF_INET && family != AF_INET6)
		return true;
	if (level == IPPROTO_TCP)
		return type == SOCK_STREAM;
	if (level == IPPROTO_UDP)
		return type == SOCK_DGRAM;
	return family == AF_INET6;
}


//! The protocol levels Renguin knows (option_to_haiku() and above).
static bool
known_level(int64 level)
{
	return level == LX_SOL_SOCKET || level == IPPROTO_IP
		|| level == IPPROTO_TCP || level == IPPROTO_UDP || level == 41
		|| level == 255;
}


int64
renguin_sys_setsockopt(int fd, int64 level, int64 option, uint64 value,
	uint64 length)
{
	TRACE("setsockopt(%d, %" B_PRId64 ", %" B_PRId64 ")\n", fd, level,
		option);
	NetlinkSocket* netlink = netlink_lookup(fd);
	if (netlink != NULL) {
		// SO_RCVBUF, NETLINK_EXT_ACK, NETLINK_GET_STRICT_CHK, socket
		// filters...: accepted. R8: group membership of uevent sockets,
		// and SO_PASSCRED (systemd's libudev wants the sender's
		// credentials with every uevent: uid 0, the kernel).
		bool uevent = netlink->protocol == LX_NETLINK_KOBJECT_UEVENT;
		int64 result = 0;
		if (uevent && level == LX_SOL_NETLINK
			&& (option == LX_NETLINK_ADD_MEMBERSHIP
				|| option == LX_NETLINK_DROP_MEMBERSHIP)) {
			uint32 group;
			if (length < sizeof(group)
				|| renguin_copy_in(&group, value, sizeof(group)) != B_OK) {
				result = -LX_EINVAL;
			} else if (group >= 1 && group <= 32) {
				if (option == LX_NETLINK_ADD_MEMBERSHIP)
					netlink->groups |= 1u << (group - 1);
				else
					netlink->groups &= ~(1u << (group - 1));
			}
		}
		bool start = uevent && netlink->groups != 0;
		mutex_unlock(&sNetlinkLock);
		if (start)
			renguin_uevent_start();
		if (result == 0 && level == LX_SOL_SOCKET && option == LX_SO_PASSCRED
			&& length >= sizeof(int32)) {
			result = renguin_encode(_user_setsockopt(fd, SOL_SOCKET,
				SO_PASSCRED_PRIVATE, (const void*)(addr_t)value,
				sizeof(int32)));
		}
		return result;
	}

	if (level == LX_SOL_SOCKET && option == LX_SO_PASSCRED) {
		// batch 16: AF_UNIX sockets get the sender's credentials with each
		// message (SCM_CREDENTIALS; Chromium's zygote learns its
		// children's process ids so); accepted without effect elsewhere
		int family = socket_family(fd);
		if (family < 0)
			return -LX_ENOTSOCK;
		if (family != AF_UNIX)
			return 0;
		if (length < sizeof(int32))
			return -LX_EINVAL;
		return renguin_encode(_user_setsockopt(fd, SOL_SOCKET,
			SO_PASSCRED_PRIVATE, (const void*)(addr_t)value, sizeof(int32)));
	}

	if (!level_fits_socket(fd, level))
		return -LX_ENOPROTOOPT;

	if (level == IPPROTO_IP && (option == 42 || option == 45)) {
		// batch 20 (found by LTP accept02): MCAST_JOIN_GROUP and
		// MCAST_LEAVE_GROUP (RFC 3678), struct group_req: the interface
		// index, then a sockaddr_storage at offset 8 (136 bytes on both
		// systems), whose address is Linux's format and is converted. Haiku
		// takes them on datagram and raw sockets only (B_NOT_SUPPORTED on
		// TCP, where Linux records the membership without use).
		const uint32 kLinuxGroupRequestSize = 136;
		if (length < kLinuxGroupRequestSize)
			return -LX_EINVAL;
		group_req request;
		memset(&request, 0, sizeof(request));
		if (renguin_copy_in(&request.gr_interface, value,
				sizeof(request.gr_interface)) != B_OK) {
			return -LX_EFAULT;
		}
		socklen_t groupLength;
		int64 result = address_from_linux_plain(value + 8, 128,
			&request.gr_group, &groupLength, false);
		if (result != 0)
			return result;
		renguin_scratch scratch;
		renguin_scratch_init(&scratch);
		uint64 userRequest = renguin_scratch_put(&scratch, &request,
			sizeof(request));
		if (userRequest == 0)
			return -LX_EFAULT;
		return renguin_encode(_user_setsockopt(fd, IPPROTO_IP,
			option == 42 ? MCAST_JOIN_GROUP : MCAST_LEAVE_GROUP,
			(const void*)(addr_t)userRequest, sizeof(request)));
	}

	// Linux faults on a NULL value of an option's size (EFAULT); Haiku
	// answers B_BAD_VALUE
	if (value == 0 && length >= sizeof(int32) && socket_type_of(fd) != 0)
		return -LX_EFAULT;

	int haikuLevel, haikuOption;
	bool accept;
	if (!option_to_haiku(level, option, &haikuLevel, &haikuOption, &accept)) {
		if (accept) {
			// Still fail on a descriptor that is not a socket.
			if (socket_family(fd) < 0)
				return -LX_ENOTSOCK;
			return 0;
		}
		return -LX_ENOPROTOOPT;
	}
	if (length > 256)
		return -LX_EINVAL;
	// int, struct linger, struct timeval and the multicast requests have
	// the same layout on both systems; the program's buffer is passed on.
	return renguin_encode(_user_setsockopt(fd, haikuLevel, haikuOption,
		(const void*)(addr_t)value, (socklen_t)length));
}


int64
renguin_sys_getsockopt(int fd, int64 level, int64 option, uint64 value,
	uint64 userLength)
{
	uint32 length;
	if (renguin_copy_in(&length, userLength, sizeof(length)) != B_OK)
		return -LX_EFAULT;
	if ((int32)length < 0)
		return -LX_EINVAL;

	if (is_netlink(fd)) {
		int32 result = 0;
		if (level == LX_SOL_SOCKET && option == LX_SO_TYPE)
			result = SOCK_RAW;
		else if (level == LX_SOL_SOCKET && option == LX_SO_DOMAIN)
			result = LX_AF_NETLINK;
		else if (level == LX_SOL_SOCKET && (option == LX_SO_RCVBUF
				|| option == LX_SO_SNDBUF))
			result = 212992;
		else if (level != LX_SOL_SOCKET || option != LX_SO_ERROR)
			return -LX_ENOPROTOOPT;
		uint32 outLength = min_c(length, sizeof(result));
		if (renguin_copy_out(value, &result, outLength) != B_OK
			|| renguin_copy_out(userLength, &outLength, sizeof(outLength))
				!= B_OK) {
			return -LX_EFAULT;
		}
		return 0;
	}

	if (level == LX_SOL_SOCKET && (option == LX_SO_DOMAIN
			|| option == LX_SO_PROTOCOL)) {
		int family = socket_family(fd);
		if (family < 0)
			return -LX_ENOTSOCK;
		int32 result;
		if (option == LX_SO_DOMAIN)
			result = family_from_haiku(family);
		else {
			int32 type = 0;
			socklen_t typeLength = sizeof(type);
			renguin_scratch scratch;
			renguin_scratch_init(&scratch);
			uint64 userType = renguin_scratch_alloc(&scratch, sizeof(type));
			uint64 userTypeLength = renguin_scratch_put(&scratch,
				&typeLength, sizeof(typeLength));
			if (userType == 0 || userTypeLength == 0
				|| _user_getsockopt(fd, SOL_SOCKET, SO_TYPE,
					(void*)(addr_t)userType,
					(socklen_t*)(addr_t)userTypeLength) != B_OK
				|| renguin_copy_in(&type, userType, sizeof(type)) != B_OK) {
				type = 0;
			}
			result = family == AF_UNIX ? 0
				: type == SOCK_STREAM ? IPPROTO_TCP
				: type == SOCK_DGRAM ? IPPROTO_UDP : 0;
		}
		uint32 outLength = min_c(length, sizeof(result));
		if (renguin_copy_out(value, &result, outLength) != B_OK
			|| renguin_copy_out(userLength, &outLength, sizeof(outLength))
				!= B_OK) {
			return -LX_EFAULT;
		}
		return 0;
	}

	if (level == LX_SOL_SOCKET && option == LX_SO_PASSCRED
		&& socket_family(fd) == AF_UNIX) {
		// batch 16: see renguin_sys_setsockopt()
		return renguin_encode(_user_getsockopt(fd, SOL_SOCKET,
			SO_PASSCRED_PRIVATE, (void*)(addr_t)value,
			(socklen_t*)(addr_t)userLength));
	}

	// batch 20 (LTP getsockopt01): a level the socket's protocol does not
	// take, or one Renguin does not know, is EOPNOTSUPP on an IP socket;
	// a NULL value of any length is EFAULT (Haiku: B_BAD_VALUE)
	if (!level_fits_socket(fd, level))
		return -LX_EOPNOTSUPP;
	if (!known_level(level)) {
		int family = socket_family(fd);
		if (family == AF_INET || family == AF_INET6)
			return -LX_EOPNOTSUPP;
	}
	if (value == 0 && length > 0 && socket_type_of(fd) != 0)
		return -LX_EFAULT;

	int haikuLevel, haikuOption;
	bool accept;
	if (!option_to_haiku(level, option, &haikuLevel, &haikuOption, &accept)) {
		if (accept) {
			int32 zero = 0;
			uint32 outLength = min_c(length, sizeof(zero));
			if (renguin_copy_out(value, &zero, outLength) != B_OK
				|| renguin_copy_out(userLength, &outLength,
					sizeof(outLength)) != B_OK) {
				return -LX_EFAULT;
			}
			return 0;
		}
		return -LX_ENOPROTOOPT;
	}

	// socklen_t is 32 bits on both; the program's buffers are used.
	status_t status = _user_getsockopt(fd, haikuLevel, haikuOption,
		(void*)(addr_t)value, (socklen_t*)(addr_t)userLength);
	if (status != B_OK)
		return renguin_encode(status);

	// Translate values that differ.
	if (haikuLevel == SOL_SOCKET && (haikuOption == SO_RCVTIMEO
			|| haikuOption == SO_SNDTIMEO) && length >= 16) {
		// Haiku's struct timeval has a 32-bit tv_usec and leaves the
		// padding after it unwritten; Linux's is 64 bits, so the program
		// read whatever its buffer held there (dyn.net_*'s "timeouts"
		// failed with tv_usec 100000 - 2^32 once that was not zero)
		struct {
			int64	seconds;
			int32	microseconds;
			int32	padding;
		} haikuTime;
		if (renguin_copy_in(&haikuTime, value, sizeof(haikuTime)) == B_OK) {
			int64 linuxTime[2] = { haikuTime.seconds,
				haikuTime.microseconds };
			renguin_copy_out(value, linuxTime, sizeof(linuxTime));
		}
	}
	if (haikuLevel == SOL_SOCKET && haikuOption == SO_ERROR && length >= 4) {
		int32 error;
		if (renguin_copy_in(&error, value, sizeof(error)) == B_OK
			&& error != 0) {
			error = renguin_errno_from_haiku(error);
			renguin_copy_out(value, &error, sizeof(error));
		}
	}
	if (haikuLevel == SOL_SOCKET && (haikuOption == SO_REUSEADDR
			|| haikuOption == SO_KEEPALIVE || haikuOption == SO_BROADCAST
			|| haikuOption == SO_REUSEPORT || haikuOption == SO_OOBINLINE
			|| haikuOption == SO_DEBUG || haikuOption == SO_DONTROUTE
			|| haikuOption == SO_ACCEPTCONN) && length >= 4) {
		// Haiku reports the option's flag bit; Linux reports 1.
		int32 flag;
		if (renguin_copy_in(&flag, value, sizeof(flag)) == B_OK) {
			flag = flag != 0 ? 1 : 0;
			renguin_copy_out(value, &flag, sizeof(flag));
		}
	}
	if (haikuLevel == SOL_SOCKET && haikuOption == SO_PEERCRED
		&& length >= sizeof(linux_ucred)) {
		// batch 16: the peer's ids as this Linux program sees its own
		// (getuid() answers 1000 for Renga's user, linux_user switch), so
		// a server comparing them (D-Bus) finds the same user
		linux_ucred credentials;
		if (renguin_copy_in(&credentials, value, sizeof(credentials))
				== B_OK) {
			credentials.uid = renguin_linux_id(credentials.uid);
			credentials.gid = renguin_linux_gid(credentials.gid);
			credentials.pid = renguin_pid_view(credentials.pid);	// R4
			renguin_copy_out(value, &credentials, sizeof(credentials));
		}
	}
	return 0;
}


// #pragma mark - socket ioctls


static int64
ifreq_out(uint64 arg, const linux_ifreq& request)
{
	return renguin_copy_out(arg, &request, sizeof(request)) == B_OK
		? 0 : -LX_EFAULT;
}


static void
linux_inet_address(linux_sockaddr* target, const uint8* address)
{
	memset(target, 0, sizeof(*target));
	linux_sockaddr_in* in = (linux_sockaddr_in*)target;
	in->sin_family = LX_AF_INET;
	memcpy(&in->sin_addr, address, 4);
}


/*!	The socket ioctls Linux programs use to list interfaces (busybox
	ifconfig, glibc's and musl's if_nametoindex() and if_indextoname(),
	net-tools). Returns B_DEV_INVALID_IOCTL for requests it does not know.
*/
int64
renguin_net_ioctl(int fd, uint32 command, uint64 arg, bool* _handled)
{
	*_handled = true;
	TRACE("ioctl(%d, %#" B_PRIx32 ")\n", fd, command);
	switch (command) {
		case LX_SIOCGIFNAME:
		case LX_SIOCGIFFLAGS:
		case LX_SIOCGIFADDR:
		case LX_SIOCGIFBRDADDR:
		case LX_SIOCGIFNETMASK:
		case LX_SIOCGIFDSTADDR:
		case LX_SIOCGIFMETRIC:
		case LX_SIOCGIFMTU:
		case LX_SIOCGIFHWADDR:
		case LX_SIOCGIFINDEX:
		case LX_SIOCGIFTXQLEN:
		{
			linux_ifreq request;
			if (renguin_copy_in(&request, arg, sizeof(request)) != B_OK)
				return -LX_EFAULT;
			request.ifr_name[LX_IFNAMSIZ - 1] = '\0';

			NetInterface interfaces[kMaxInterfaces];
			int count = collect_interfaces(interfaces, kMaxInterfaces);
			const NetInterface* interface;
			if (command == LX_SIOCGIFNAME) {
				interface = find_interface_by_index(interfaces, count,
					(uint32)request.value);
			} else {
				interface = find_interface_by_name(interfaces, count,
					request.ifr_name, false);
			}
			if (interface == NULL)
				return -LX_ENODEV;

			switch (command) {
				case LX_SIOCGIFNAME:
					strlcpy(request.ifr_name, interface->name, LX_IFNAMSIZ);
					break;
				case LX_SIOCGIFINDEX:
					request.value = interface->index;
					break;
				case LX_SIOCGIFFLAGS:
					// ifr_flags is a short on Linux
					memset(request.pad, 0, sizeof(request.pad));
					*(uint16*)request.pad = (uint16)interface->flags;
					break;
				case LX_SIOCGIFMTU:
					request.value = interface->mtu;
					break;
				case LX_SIOCGIFMETRIC:
					request.value = 0;
					break;
				case LX_SIOCGIFTXQLEN:
					request.value = 1000;
					break;
				case LX_SIOCGIFHWADDR:
					memset(request.pad, 0, sizeof(request.pad));
					request.addr.sa_family = interface->type;
					memcpy(request.addr.sa_data, interface->hardwareAddress,
						min_c(interface->hardwareLength, 14));
					break;
				default:
				{
					NetAddress addresses[kMaxInterfaces];
					int addressCount = collect_addresses(AF_INET, interfaces,
						count, addresses, kMaxInterfaces);
					const NetAddress* address = NULL;
					for (int i = 0; i < addressCount; i++) {
						if (addresses[i].index == interface->index) {
							address = &addresses[i];
							break;
						}
					}
					if (address == NULL)
						return -LX_EADDRNOTAVAIL;
					uint8 bytes[4];
					if (command == LX_SIOCGIFADDR
						|| command == LX_SIOCGIFDSTADDR) {
						memcpy(bytes, address->address, 4);
					} else if (command == LX_SIOCGIFBRDADDR) {
						if (!address->hasBroadcast)
							return -LX_EADDRNOTAVAIL;
						memcpy(bytes, address->broadcast, 4);
					} else {
						uint32 mask = address->prefixLength == 0 ? 0
							: B_HOST_TO_BENDIAN_INT32(~(uint32)0
								<< (32 - address->prefixLength));
						memcpy(bytes, &mask, 4);
					}
					linux_inet_address(&request.addr, bytes);
					break;
				}
			}
			return ifreq_out(arg, request);
		}

		case LX_SIOCGIFCONF:
		{
			linux_ifconf config;
			if (renguin_copy_in(&config, arg, sizeof(config)) != B_OK)
				return -LX_EFAULT;
			NetInterface interfaces[kMaxInterfaces];
			int count = collect_interfaces(interfaces, kMaxInterfaces);
			NetAddress addresses[kMaxInterfaces];
			int addressCount = collect_addresses(AF_INET, interfaces, count,
				addresses, kMaxInterfaces);
			int32 written = 0;
			for (int i = 0; i < addressCount; i++) {
				if (config.ifc_buf != 0
					&& written + (int32)sizeof(linux_ifreq)
						> config.ifc_len) {
					break;
				}
				if (config.ifc_buf != 0) {
					const NetInterface* interface = find_interface_by_index(
						interfaces, count, addresses[i].index);
					linux_ifreq request;
					memset(&request, 0, sizeof(request));
					strlcpy(request.ifr_name,
						interface != NULL ? interface->name : "?",
						LX_IFNAMSIZ);
					linux_inet_address(&request.addr, addresses[i].address);
					if (renguin_copy_out(config.ifc_buf + written, &request,
							sizeof(request)) != B_OK) {
						return -LX_EFAULT;
					}
				}
				written += sizeof(linux_ifreq);
			}
			config.ifc_len = written;
			if (renguin_copy_out(arg, &config, sizeof(int32)) != B_OK)
				return -LX_EFAULT;
			return 0;
		}

		case LX_SIOCATMARK:
		{
			int result = _user_sockatmark(fd);
			if (result < 0)
				return renguin_encode(result);
			int32 value = result;
			return renguin_copy_out(arg, &value, sizeof(value)) == B_OK
				? 0 : -LX_EFAULT;
		}
	}

	*_handled = false;
	return -LX_ENOTTY;
}

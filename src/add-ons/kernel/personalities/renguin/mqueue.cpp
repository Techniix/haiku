/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * R19: POSIX message queues for Linux programs: mq_open, mq_unlink,
 * mq_timedsend, mq_timedreceive, mq_notify and mq_getsetattr (x86-64 calls
 * 240-245), on Renga's native queues (src/system/kernel/posix/mqueue.cpp,
 * the ones libroot's mq_open() uses). Native and Linux programs therefore
 * share one namespace of queues, and a descriptor is an ordinary file
 * descriptor in both (poll, select and epoll work, fork inherits it, exec
 * closes it).
 *
 * What is translated: the name (Linux's C library passes it without the
 * leading '/'), the open flags, the umask (Linux's kernel applies it,
 * Haiku's libroot does), O_NONBLOCK in mq_attr.mq_flags, absolute
 * CLOCK_REALTIME timespecs into Haiku's absolute real-time timeouts, and the
 * sigevent's signal number. struct mq_attr has the same layout on both.
 *
 * Not supported: mq_notify() with SIGEV_THREAD, which glibc implements
 * with a netlink socket the kernel writes a cookie to (EINVAL here, so
 * glibc reports the failure); SIGEV_NONE and SIGEV_SIGNAL work. read() of a
 * queue descriptor (Linux's "QSIZE:..." line) is not provided, nor queues
 * in a mounted mqueue file system (mountfs.cpp's mqueue is empty).
 *
 * Reuse (M-6): FreeBSD's Linuxulator maps these calls the same way onto
 * its native kmq_* calls (sys/compat/linux/linux_misc.c, linux_mq_open()
 * and the rest); nothing was imported, the native side already existed.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <fcntl.h>
#include <limits.h>
#include <mqueue.h>
#include <signal.h>
#include <string.h>

#include <kernel.h>
#include <posix/mqueue.h>


// struct sigevent, x86-64 (64 bytes); see timers.cpp
struct linux_mq_sigevent {
	uint64	sigev_value;
	int32	sigev_signo;
	int32	sigev_notify;
	uint8	_pad[48];
};

#define LX_MQ_SIGEV_SIGNAL	0
#define LX_MQ_SIGEV_NONE	1


static int
haiku_mq_flags(uint64 linuxFlags)
{
	int flags = linuxFlags & O_ACCMODE;		// the same values on both
	if ((linuxFlags & LX_O_CREAT) != 0)
		flags |= O_CREAT;
	if ((linuxFlags & LX_O_EXCL) != 0)
		flags |= O_EXCL;
	if ((linuxFlags & LX_O_NONBLOCK) != 0)
		flags |= O_NONBLOCK;
	return flags;
}


/*!	Reads a Linux absolute CLOCK_REALTIME timeout; 0: none (wait forever).
*/
static int64
mq_timeout(uint64 userTimeout, uint32& _flags, bigtime_t& _timeout)
{
	_flags = 0;
	_timeout = B_INFINITE_TIMEOUT;
	if (userTimeout == 0)
		return 0;

	linux_timespec time;
	if (renguin_copy_in(&time, userTimeout, sizeof(time)) != B_OK)
		return -LX_EFAULT;
	if (time.tv_sec < 0 || time.tv_nsec < 0 || time.tv_nsec >= 1000000000)
		return -LX_EINVAL;

	_flags = B_ABSOLUTE_TIMEOUT | B_TIMEOUT_REAL_TIME_BASE;
	_timeout = (bigtime_t)time.tv_sec * 1000000 + time.tv_nsec / 1000;
	return 0;
}


int64
renguin_sys_mq_open(uint64 userName, uint64 linuxFlags, uint64 mode,
	uint64 userAttr)
{
	// Linux's kernel gets the name without the leading '/'.
	char name[NAME_MAX + 2];
	name[0] = '/';
	ssize_t length = renguin_copy_string_in(name + 1, userName, NAME_MAX + 1);
	if (length == B_NAME_TOO_LONG)
		return -LX_ENAMETOOLONG;
	if (length < 0)
		return -LX_EFAULT;
	if (length > NAME_MAX - 1)
		return -LX_ENAMETOOLONG;
	if (length == 0)
		return -LX_ENOENT;
	if (strchr(name + 1, '/') != NULL)
		return -LX_EACCES;

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 scratchName = renguin_scratch_put(&scratch, name, length + 2);
	uint64 scratchAttr = 0;
	if (scratchName == 0)
		return -LX_ENOMEM;
	if ((linuxFlags & LX_O_CREAT) != 0 && userAttr != 0) {
		mq_attr attr;
		if (renguin_copy_in(&attr, userAttr, sizeof(attr)) != B_OK)
			return -LX_EFAULT;
		scratchAttr = renguin_scratch_put(&scratch, &attr, sizeof(attr));
		if (scratchAttr == 0)
			return -LX_ENOMEM;
	}

	mode_t permissions = mode & 0777 & ~renguin_current_umask();
	return renguin_encode(_user_mqueue_open((const char*)(addr_t)scratchName,
		haiku_mq_flags(linuxFlags), permissions,
		(const mq_attr*)(addr_t)scratchAttr));
}


int64
renguin_sys_mq_unlink(uint64 userName)
{
	char name[NAME_MAX + 2];
	name[0] = '/';
	ssize_t length = renguin_copy_string_in(name + 1, userName, NAME_MAX + 1);
	if (length == B_NAME_TOO_LONG)
		return -LX_ENAMETOOLONG;
	if (length < 0)
		return -LX_EFAULT;
	if (length > NAME_MAX - 1)
		return -LX_ENAMETOOLONG;
	if (length == 0)
		return -LX_ENOENT;
	if (strchr(name + 1, '/') != NULL)
		return -LX_EACCES;

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 scratchName = renguin_scratch_put(&scratch, name, length + 2);
	if (scratchName == 0)
		return -LX_ENOMEM;
	return renguin_encode(_user_mqueue_unlink(
		(const char*)(addr_t)scratchName));
}


int64
renguin_sys_mq_timedsend(uint64 fd, uint64 buffer, uint64 length,
	uint64 priority, uint64 userTimeout)
{
	uint32 flags;
	bigtime_t timeout;
	int64 error = mq_timeout(userTimeout, flags, timeout);
	if (error != 0)
		return error;
	if (priority >= MQ_PRIO_MAX)
		return -LX_EINVAL;

	return renguin_encode(_user_mqueue_send((int)fd,
		(const void*)(addr_t)buffer, (size_t)length, (uint32)priority, flags,
		timeout));
}


int64
renguin_sys_mq_timedreceive(uint64 fd, uint64 buffer, uint64 length,
	uint64 userPriority, uint64 userTimeout)
{
	uint32 flags;
	bigtime_t timeout;
	int64 error = mq_timeout(userTimeout, flags, timeout);
	if (error != 0)
		return error;

	return renguin_encode(_user_mqueue_receive((int)fd,
		(void*)(addr_t)buffer, (size_t)length, (uint32*)(addr_t)userPriority,
		flags, timeout));
}


int64
renguin_sys_mq_notify(uint64 fd, uint64 userEvent)
{
	if (userEvent == 0)
		return renguin_encode(_user_mqueue_notify((int)fd, NULL, NULL));

	linux_mq_sigevent linuxEvent;
	if (renguin_copy_in(&linuxEvent, userEvent, sizeof(linuxEvent)) != B_OK)
		return -LX_EFAULT;

	struct sigevent event;
	memset(&event, 0, sizeof(event));
	switch (linuxEvent.sigev_notify) {
		case LX_MQ_SIGEV_NONE:
			event.sigev_notify = SIGEV_NONE;
			break;
		case LX_MQ_SIGEV_SIGNAL:
		{
			int signal = linuxEvent.sigev_signo;
			if (signal <= 0 || signal > RENGUIN_NSIG)
				return -LX_EINVAL;
			int haikuSignal = renguin_signal_to_haiku(signal);
			if (haikuSignal <= 0)
				return -LX_EINVAL;
			event.sigev_notify = SIGEV_SIGNAL;
			event.sigev_signo = haikuSignal;
			break;
		}
		default:
			// SIGEV_THREAD (glibc's netlink cookie) and anything else
			return -LX_EINVAL;
	}
	event.sigev_value.sival_ptr = (void*)(addr_t)linuxEvent.sigev_value;

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 scratchEvent = renguin_scratch_put(&scratch, &event, sizeof(event));
	if (scratchEvent == 0)
		return -LX_ENOMEM;
	return renguin_encode(_user_mqueue_notify((int)fd,
		(const struct sigevent*)(addr_t)scratchEvent, NULL));
}


int64
renguin_sys_mq_getsetattr(uint64 fd, uint64 userNewAttr, uint64 userOldAttr)
{
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);

	uint64 scratchNew = 0;
	if (userNewAttr != 0) {
		mq_attr attr;
		if (renguin_copy_in(&attr, userNewAttr, sizeof(attr)) != B_OK)
			return -LX_EFAULT;
		attr.mq_flags = (attr.mq_flags & LX_O_NONBLOCK) != 0 ? O_NONBLOCK : 0;
		scratchNew = renguin_scratch_put(&scratch, &attr, sizeof(attr));
		if (scratchNew == 0)
			return -LX_ENOMEM;
	}
	uint64 scratchOld = 0;
	if (userOldAttr != 0) {
		scratchOld = renguin_scratch_alloc(&scratch, sizeof(mq_attr));
		if (scratchOld == 0)
			return -LX_ENOMEM;
	}

	status_t status = _user_mqueue_getsetattr((int)fd,
		(const mq_attr*)(addr_t)scratchNew, (mq_attr*)(addr_t)scratchOld);
	if (status != B_OK)
		return renguin_encode(status);

	if (userOldAttr != 0) {
		mq_attr attr;
		if (user_memcpy(&attr, (void*)(addr_t)scratchOld, sizeof(attr))
				!= B_OK) {
			return -LX_EFAULT;
		}
		attr.mq_flags = (attr.mq_flags & O_NONBLOCK) != 0 ? LX_O_NONBLOCK : 0;
		if (renguin_copy_out(userOldAttr, &attr, sizeof(attr)) != B_OK)
			return -LX_EFAULT;
	}
	return 0;
}

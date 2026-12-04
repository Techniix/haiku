/*
** Copyright 2004, Axel Dörfler, axeld@pinc-software.de. All rights reserved.
** Distributed under the terms of the MIT License.
*/


#include <syscalls.h>

#include <sys/uio.h>
#include <errno.h>

#include <errno_private.h>
#include <syscall_utils.h>


ssize_t
readv(int fd, const struct iovec *vecs, int count)
{
	ssize_t bytes;
	if (count < 0) {
		__set_errno(B_BAD_VALUE);
		return -1;
	}
	bytes = _kern_readv(fd, -1, vecs, count);

	RETURN_AND_SET_ERRNO(bytes);
}


ssize_t
readv_pos(int fd, off_t pos, const struct iovec *vecs, int count)
{
	ssize_t bytes;
	if (pos < 0 || count < 0) {
		__set_errno(B_BAD_VALUE);
		return -1;
	}
	bytes = _kern_readv(fd, pos, vecs, count);

	RETURN_AND_SET_ERRNO(bytes);
}


ssize_t
writev(int fd, const struct iovec *vecs, int count)
{
	ssize_t bytes;
	if (count < 0) {
		__set_errno(B_BAD_VALUE);
		return -1;
	}
	bytes = _kern_writev(fd, -1, vecs, count);

	RETURN_AND_SET_ERRNO(bytes);
}


ssize_t
writev_pos(int fd, off_t pos, const struct iovec *vecs, int count)
{
	ssize_t bytes;
	if (pos < 0 || count < 0) {
		__set_errno(B_BAD_VALUE);
		return -1;
	}
	bytes = _kern_writev(fd, pos, vecs, count);

	RETURN_AND_SET_ERRNO(bytes);
}



/* Renga (roadmap F-69, R7): process_vm_readv() and process_vm_writev(),
   Linux's calls for another process's memory (src/system/kernel/vm/
   process_vm.cpp). The counts are unsigned long, as in glibc; the kernel
   refuses more than IOV_MAX vectors. Not in the kernel's copy of this
   file. */
#ifndef _KERNEL_MODE
ssize_t
process_vm_readv(pid_t pid, const struct iovec *localVectors,
	unsigned long localCount, const struct iovec *remoteVectors,
	unsigned long remoteCount, unsigned long flags)
{
	if (flags > 0xffffffffUL) {
		__set_errno(B_BAD_VALUE);
		return -1;
	}
	RETURN_AND_SET_ERRNO(_kern_process_vm_readv(pid, localVectors,
		localCount, remoteVectors, remoteCount, (uint32)flags));
}


ssize_t
process_vm_writev(pid_t pid, const struct iovec *localVectors,
	unsigned long localCount, const struct iovec *remoteVectors,
	unsigned long remoteCount, unsigned long flags)
{
	if (flags > 0xffffffffUL) {
		__set_errno(B_BAD_VALUE);
		return -1;
	}
	RETURN_AND_SET_ERRNO(_kern_process_vm_writev(pid, localVectors,
		localCount, remoteVectors, remoteCount, (uint32)flags));
}
#endif	/* !_KERNEL_MODE */

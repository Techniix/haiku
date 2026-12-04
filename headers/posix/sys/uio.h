/*
 * Copyright 2002-2012 Haiku, Inc. All Rights Reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _SYS_UIO_H
#define _SYS_UIO_H


#include <features.h>
#include <sys/types.h>


typedef struct iovec {
	void  *iov_base;
	size_t iov_len;
} iovec;


#ifdef __cplusplus
extern "C" {
#endif

ssize_t readv(int fd, const struct iovec *vector, int count);
ssize_t readv_pos(int fd, off_t pos, const struct iovec *vec, int count);
ssize_t writev(int fd, const struct iovec *vector, int count);
ssize_t writev_pos(int fd, off_t pos, const struct iovec *vec, int count);

#if !defined(_POSIX_C_SOURCE) || defined(_DEFAULT_SOURCE) \
	|| defined(_GNU_SOURCE)
/* Renga (roadmap F-69, R7): another process's memory, as Linux's
   process_vm_readv(2) and process_vm_writev(2) (glibc 2.15+). See
   3rdparty/ce/PORTING.md, "Another process's memory (process_vm_readv)". */
ssize_t process_vm_readv(pid_t pid, const struct iovec *localVectors,
	unsigned long localCount, const struct iovec *remoteVectors,
	unsigned long remoteCount, unsigned long flags);
ssize_t process_vm_writev(pid_t pid, const struct iovec *localVectors,
	unsigned long localCount, const struct iovec *remoteVectors,
	unsigned long remoteCount, unsigned long flags);
#endif

#ifdef __cplusplus
}
#endif

#endif /* _SYS_UIO_H */

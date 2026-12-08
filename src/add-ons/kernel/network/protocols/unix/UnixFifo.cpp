/*
 * Copyright 2008, Ingo Weinhold, ingo_weinhold@gmx.de.
 * Distributed under the terms of the MIT License.
 */

#include "UnixFifo.h"

#include <new>

#include <AutoDeleter.h>

#include <net_stack.h>
#include <util/ring_buffer.h>

#include <unix_credentials.h>

#include "unix.h"


#define UNIX_FIFO_DEBUG_LEVEL	0
#define UNIX_DEBUG_LEVEL		UNIX_FIFO_DEBUG_LEVEL
#include "UnixDebug.h"


// Renga (F-58): at most this many datagrams wait in one queue (messages of
// 0 bytes take no room in the ring buffer).
static const size_t kMaxQueuedDatagrams = 4096;


// #pragma mark - UnixRequest


UnixRequest::UnixRequest(const iovec* vecs, size_t count,
		ancillary_data_container* ancillaryData,
		struct sockaddr_storage* address, bool clone)
	:
	fVecs(vecs),
	fVecCount(count),
	fAncillaryData(ancillaryData),
	fTotalSize(0),
	fBytesTransferred(0),
	fVecIndex(0),
	fVecOffset(0),
	fAddress(address),
	fClone(clone)
{
	for (size_t i = 0; i < fVecCount; i++)
		fTotalSize += fVecs[i].iov_len;
}


void
UnixRequest::AddBytesTransferred(size_t size)
{
	fBytesTransferred += size;

	// also adjust the current iovec index/offset
	while (fVecIndex < fVecCount
			&& fVecs[fVecIndex].iov_len - fVecOffset <= size) {
		size -= fVecs[fVecIndex].iov_len - fVecOffset;
		fVecIndex++;
		fVecOffset = 0;
	}

	if (fVecIndex < fVecCount)
		fVecOffset += size;
}


bool
UnixRequest::GetCurrentChunk(void*& data, size_t& size)
{
	while (fVecIndex < fVecCount
			&& fVecOffset >= fVecs[fVecIndex].iov_len) {
		fVecIndex++;
		fVecOffset = 0;
	}
	if (fVecIndex >= fVecCount)
		return false;

	data = (uint8*)fVecs[fVecIndex].iov_base + fVecOffset;
	size = fVecs[fVecIndex].iov_len - fVecOffset;
	return true;
}


void
UnixRequest::UnsetAncillaryData()
{
	fAncillaryData = NULL;
}


void
UnixRequest::AddAncillaryData(ancillary_data_container* data)
{
	if (fAncillaryData != NULL) {
		gStackModule->move_ancillary_data(data, fAncillaryData);
		gStackModule->delete_ancillary_data_container(data);
	} else
		fAncillaryData = data;
}


status_t
UnixRequest::CloneAncillaryData(ancillary_data_container* data)
{
	if (fAncillaryData == NULL) {
		fAncillaryData = gStackModule->create_ancillary_data_container();
		if (fAncillaryData == NULL)
			return B_NO_MEMORY;
	}

	return gStackModule->clone_ancillary_data(data, fAncillaryData);
}


// #pragma mark - UnixBufferQueue


/*!	Renga (fix/unix-scm-rights-boundary): whether \a container carries
	descriptors (SCM_RIGHTS), not only the sender's credentials
*/
static bool
carries_descriptors(ancillary_data_container* container)
{
	ancillary_data_header header;
	void* data = NULL;
	while ((data = gStackModule->next_ancillary_data(container, data,
			&header)) != NULL) {
		if (header.level == SOL_SOCKET && header.type == SCM_RIGHTS)
			return true;
	}
	return false;
}


UnixBufferQueue::UnixBufferQueue(size_t capacity, UnixFifoType type)
	:
	fBuffer(NULL),
	fCapacity(capacity),
	fDatagramCount(0),
	fType(type)
{
}


UnixBufferQueue::~UnixBufferQueue()
{
	while (AncillaryDataEntry* entry = fAncillaryData.RemoveHead()) {
		gStackModule->delete_ancillary_data_container(entry->data);
		delete entry;
	}

	while (DatagramEntry* entry = fDatagrams.RemoveHead()) {
		if (entry->ancillaryData != NULL)
			gStackModule->delete_ancillary_data_container(entry->ancillaryData);
		delete entry;
	}

	delete_ring_buffer(fBuffer);
}


status_t
UnixBufferQueue::Init()
{
	fBuffer = create_ring_buffer(fCapacity);
	if (fBuffer == NULL)
		return B_NO_MEMORY;
	return B_OK;
}


size_t
UnixBufferQueue::Readable() const
{
	return ring_buffer_readable(fBuffer);
}


size_t
UnixBufferQueue::Writable() const
{
	// Renga (F-58): messages of 0 bytes take no room in the ring buffer;
	// the number of queued messages is limited instead.
	if (fType == UnixFifoType::Datagram
		&& fDatagramCount >= kMaxQueuedDatagrams) {
		return 0;
	}
	return ring_buffer_writable(fBuffer);
}


bool
UnixBufferQueue::HasMessage() const
{
	if (fType == UnixFifoType::Datagram)
		return fDatagramCount > 0;
	return Readable() > 0;
}


/*!	Renga (fix/unix-creds-boundary): the sender's credentials in
	\a container (SCM_CREDENTIALS_PRIVATE, unix_credentials.h), if any
*/
static bool
find_credentials(ancillary_data_container* container, ucred& _credentials)
{
	ancillary_data_header header;
	void* data = NULL;
	while ((data = gStackModule->next_ancillary_data(container, data,
			&header)) != NULL) {
		if (header.level == SOL_SOCKET
			&& header.type == SCM_CREDENTIALS_PRIVATE
			&& header.len == sizeof(ucred)) {
			memcpy(&_credentials, data, sizeof(ucred));
			return true;
		}
	}
	return false;
}


/*!	The number of bytes a stream read may take from the queue, at most
	\a readable. Ancillary data that starts at the first byte to be read
	belongs to this read. The read ends before the first byte of a later
	write
	- that carries descriptors (fix/unix-scm-rights-boundary): one read
	  merged the descriptors of several writes, so a reader with room for
	  fewer (libwayland: 28) lost the rest and its data and descriptors went
	  out of step (Xwayland died with "file descriptor expected");
	- or whose credentials differ from those of the read's first write
	  (fix/unix-creds-boundary): a read joined the writes of different
	  senders and returned the first one's credentials for all of them.
	  Data left over from a write that an earlier read began has no
	  credentials of its own any more, so it differs from any.
	Linux also ends a read after a message with descriptors, and never
	joins messages with different credentials.
*/
size_t
UnixBufferQueue::_ReadBoundary(size_t readable) const
{
	size_t position = 0;
	bool firstHasCredentials = false;
	ucred firstCredentials = {};
	for (AncillaryDataList::ConstIterator it = fAncillaryData.GetIterator();
			AncillaryDataEntry* entry = it.Next();) {
		position += entry->offset;
		if (position >= readable)
			break;

		ucred credentials;
		bool hasCredentials = find_credentials(entry->data, credentials);
		if (position == 0) {
			// the read's first write
			firstHasCredentials = hasCredentials;
			if (hasCredentials)
				firstCredentials = credentials;
			continue;
		}
		if (carries_descriptors(entry->data))
			return position;
		if (hasCredentials && (!firstHasCredentials
				|| credentials.pid != firstCredentials.pid
				|| credentials.uid != firstCredentials.uid
				|| credentials.gid != firstCredentials.gid)) {
			return position;
		}
	}
	return readable;
}


status_t
UnixBufferQueue::Read(UnixRequest& request)
{
	bool user = gStackModule->is_syscall();

	size_t readable = Readable();
	const bool clone = request.IsClone();
	void* data;
	size_t size;

	DatagramEntry* datagramEntry = NULL;
	if (fType == UnixFifoType::Datagram) {
		datagramEntry = fDatagrams.Head();
		if (datagramEntry == NULL)
			return B_ERROR;

		if (datagramEntry->size > readable)
			TRACE("UnixBufferQueue::Read(): expected to read a datagram of size %lu, "
				"but only %lu bytes are readable\n", datagramEntry->size, readable);
		else
			readable = datagramEntry->size;
	} else {
		readable = _ReadBoundary(readable);
	}

	while (readable > 0 && request.GetCurrentChunk(data, size)) {
		if (size > readable)
			size = readable;

		ssize_t bytesRead;
		if (user) {
			if (clone) {
				bytesRead = ring_buffer_user_peek(fBuffer, request.BytesTransferred(),
					(uint8*)data, size);
			} else {
				bytesRead = ring_buffer_user_read(fBuffer, (uint8*)data, size);
			}
		} else {
			if (clone) {
				bytesRead = ring_buffer_peek(fBuffer, request.BytesTransferred(),
					(uint8*)data, size);
			} else {
				bytesRead = ring_buffer_read(fBuffer, (uint8*)data, size);
			}
		}
		if (bytesRead < 0)
			return bytesRead;
		if (bytesRead == 0)
			return B_ERROR;

		if (clone) {
			// Clone ancillary data afterwards
		} else if (AncillaryDataEntry* entry = fAncillaryData.Head()) {
			// Adjust ancillary data entry offsets, respectively attach the ones
			// that belong to the read data to the request.
			size_t offsetDelta = bytesRead;
			while (entry != NULL && offsetDelta > entry->offset) {
				// entry data have been read -- add ancillary data to request
				fAncillaryData.RemoveHead();
				offsetDelta -= entry->offset;
				request.AddAncillaryData(entry->data);
				delete entry;

				entry = fAncillaryData.Head();
			}

			if (entry != NULL)
				entry->offset -= offsetDelta;
		}

		request.AddBytesTransferred(bytesRead);
		readable -= bytesRead;
	}

	if (!clone && fType == UnixFifoType::Datagram) {
		fDatagrams.RemoveHead();
		fDatagramCount--;

		// Renga (F-58): the datagram's own ancillary data
		if (datagramEntry->ancillaryData != NULL) {
			request.AddAncillaryData(datagramEntry->ancillaryData);
			datagramEntry->ancillaryData = NULL;
		}

		if (request.Address() != NULL)
			memcpy(request.Address(), &datagramEntry->address, sizeof(datagramEntry->address));
		delete datagramEntry;

		if (readable > 0) {
			ring_buffer_flush(fBuffer, readable);
			if (AncillaryDataEntry* entry = fAncillaryData.Head()) {
				size_t offsetDelta = readable;
				while (entry != NULL && offsetDelta > entry->offset) {
					fAncillaryData.RemoveHead();
					offsetDelta -= entry->offset;
					gStackModule->delete_ancillary_data_container(entry->data);
					delete entry;

					entry = fAncillaryData.Head();
				}

				if (entry != NULL)
					entry->offset -= offsetDelta;
			}
			// for MSG_TRUNC on atomic sockets
			request.AddBytesTransferred(readable);
		}
	}

	if (clone) {
		// Renga (fix/unix-scm-rights-boundary): the offsets are relative to
		// the previous entry; an error is no longer ignored
		AncillaryDataEntry* entry = fAncillaryData.Head();
		size_t position = entry != NULL ? entry->offset : 0;
		while (entry != NULL
			&& (size_t)request.BytesTransferred() > position) {
			status_t error = request.CloneAncillaryData(entry->data);
			if (error != B_OK)
				return error;
			entry = fAncillaryData.GetNext(entry);
			if (entry != NULL)
				position += entry->offset;
		}
		if (fType == UnixFifoType::Datagram && request.Address() != NULL)
			memcpy(request.Address(), &datagramEntry->address, sizeof(datagramEntry->address));
		if (fType == UnixFifoType::Datagram
			&& datagramEntry->ancillaryData != NULL) {
			status_t error = request.CloneAncillaryData(
				datagramEntry->ancillaryData);
			if (error != B_OK)
				return error;
		}
	}


	return B_OK;
}


status_t
UnixBufferQueue::Write(UnixRequest& request)
{
	bool user = gStackModule->is_syscall();

	size_t writable = Writable();
	void* data;
	size_t size;

	DatagramEntry* datagramEntry = NULL;
	ObjectDeleter<DatagramEntry> datagramEntryDeleter;
	if (fType == UnixFifoType::Datagram) {
		datagramEntry = new(std::nothrow) DatagramEntry;
		if (datagramEntry == NULL)
			return B_NO_MEMORY;

		datagramEntryDeleter.SetTo(datagramEntry);
		if (request.Address() != NULL)
			memcpy(&datagramEntry->address, request.Address(), sizeof(datagramEntry->address));
		datagramEntry->size = request.TotalSize();

		// This should have been handled in UnixFifo
		if (writable < datagramEntry->size) {
			TRACE("UnixBufferQueue::Write(): not enough space for"
				"datagram of size %lu (%lu bytes left)\n", datagramEntry->size, writable);
			return B_ERROR;
		}
	}

	// If the request has ancillary data create an entry first. (A
	// datagram keeps its own, see below.)
	AncillaryDataEntry* ancillaryEntry = NULL;
	ObjectDeleter<AncillaryDataEntry> ancillaryEntryDeleter;
	if (writable > 0 && request.AncillaryData() != NULL
		&& fType != UnixFifoType::Datagram) {
		ancillaryEntry = new(std::nothrow) AncillaryDataEntry;
		if (ancillaryEntry == NULL)
			return B_NO_MEMORY;

		ancillaryEntryDeleter.SetTo(ancillaryEntry);
		ancillaryEntry->data = request.AncillaryData();
		ancillaryEntry->offset = Readable();

		// The offsets are relative to the previous entry.
		AncillaryDataList::Iterator it = fAncillaryData.GetIterator();
		while (AncillaryDataEntry* entry = it.Next())
			ancillaryEntry->offset -= entry->offset;
			// TODO: This is inefficient when the list is long. Rather also
			// store and maintain the absolute offset of the last queued entry.
	}

	// write as much as we can
	while (writable > 0 && request.GetCurrentChunk(data, size)) {
		if (size > writable)
			size = writable;

		ssize_t bytesWritten;
		if (user)
			bytesWritten = ring_buffer_user_write(fBuffer, (uint8*)data, size);
		else
			bytesWritten = ring_buffer_write(fBuffer, (uint8*)data, size);

		if (bytesWritten < 0)
			return bytesWritten;
		if (bytesWritten == 0)
			return B_ERROR;

		if (ancillaryEntry != NULL) {
			fAncillaryData.Add(ancillaryEntry);
			ancillaryEntryDeleter.Detach();
			request.UnsetAncillaryData();
			ancillaryEntry = NULL;
		}

		request.AddBytesTransferred(bytesWritten);
		writable -= bytesWritten;
	}

	if (fType == UnixFifoType::Datagram) {
		// Renga (F-58): the ancillary data (SCM_RIGHTS) goes with the
		// datagram, also when it has no bytes. net_socket.cpp leaves the
		// container to the protocol only when bytes were sent, so a message
		// of 0 bytes gets a copy (the descriptors are referenced again).
		if (request.AncillaryData() != NULL) {
			if (request.TotalSize() > 0) {
				datagramEntry->ancillaryData = request.AncillaryData();
				request.UnsetAncillaryData();
			} else {
				ancillary_data_container* copy
					= gStackModule->create_ancillary_data_container();
				if (copy == NULL)
					return B_NO_MEMORY;
				status_t error = gStackModule->clone_ancillary_data(
					request.AncillaryData(), copy);
				if (error != B_OK) {
					gStackModule->delete_ancillary_data_container(copy);
					return error;
				}
				datagramEntry->ancillaryData = copy;
			}
		}
		fDatagrams.Add(datagramEntry);
		fDatagramCount++;
		datagramEntryDeleter.Detach();
	}

	return B_OK;
}


status_t
UnixBufferQueue::SetCapacity(size_t capacity)
{
	if (capacity < ring_buffer_readable(fBuffer))
		return B_OK;

	ring_buffer* newBuffer = create_ring_buffer(capacity);
	if (newBuffer == NULL)
		return B_NO_MEMORY;

	ring_buffer_move(newBuffer, ring_buffer_readable(fBuffer), fBuffer);
	delete_ring_buffer(fBuffer);

	fBuffer = newBuffer;
	fCapacity = capacity;

	return B_OK;
}


// #pragma mark -


UnixFifo::UnixFifo(size_t capacity, UnixFifoType type)
	:
	fBuffer(capacity, type),
	fReaders(),
	fWriters(),
	fReadRequested(0),
	fWriteRequested(0),
	fShutdown(0),
	fType(type)

{
	fReadCondition.Init(this, "unix fifo read");
	fWriteCondition.Init(this, "unix fifo write");
	mutex_init(&fLock, "unix fifo");
}


UnixFifo::~UnixFifo()
{
	mutex_destroy(&fLock);
}


status_t
UnixFifo::Init()
{
	return fBuffer.Init();
}


void
UnixFifo::Shutdown(uint32 shutdown)
{
	TRACE("[%" B_PRId32 "] %p->UnixFifo::Shutdown(0x%" B_PRIx32 ")\n",
		find_thread(NULL), this, shutdown);

	fShutdown |= shutdown;

	if (shutdown != 0) {
		// Shutting down either end also effects the other, so notify both.
		fReadCondition.NotifyAll();
		fWriteCondition.NotifyAll();
	}
}


ssize_t
UnixFifo::Read(const iovec* vecs, size_t vecCount,
	ancillary_data_container** _ancillaryData,
	struct sockaddr_storage* address, bigtime_t timeout, bool peek)
{
	TRACE("[%" B_PRId32 "] %p->UnixFifo::Read(%p, %ld, %" B_PRIdBIGTIME ") %d\n",
		find_thread(NULL), this, vecs, vecCount, timeout, peek);

	if (IsReadShutdown() && !fBuffer.HasMessage())
		RETURN_ERROR(UNIX_FIFO_SHUTDOWN);

	UnixRequest request(vecs, vecCount, NULL, address, peek);
	fReaders.Add(&request);
	fReadRequested += request.TotalSize();

	status_t error = _Read(request, timeout);

	bool firstInQueue = fReaders.Head() == &request;
	fReaders.Remove(&request);
	fReadRequested -= request.TotalSize();

	if (firstInQueue && !fReaders.IsEmpty() && fBuffer.HasMessage()
			&& !IsReadShutdown()) {
		// There's more to read, other readers, and we were first in the queue.
		// So we need to notify the others.
		fReadCondition.NotifyAll();
	}

	if ((request.BytesTransferred() > 0
			|| (fType == UnixFifoType::Datagram && error == B_OK && !peek))
		&& !fWriters.IsEmpty() && !IsWriteShutdown()) {
		// We read something and there are writers. Notify them
		fWriteCondition.NotifyAll();
	}

	*_ancillaryData = request.AncillaryData();

	if (request.BytesTransferred() > 0) {
		if (request.BytesTransferred() > SSIZE_MAX)
			RETURN_ERROR(SSIZE_MAX);
		RETURN_ERROR((ssize_t)request.BytesTransferred());
	}

	RETURN_ERROR(error);
}


ssize_t
UnixFifo::Write(const iovec* vecs, size_t vecCount,
	ancillary_data_container* ancillaryData,
	const struct sockaddr_storage* address, bigtime_t timeout)
{
	TRACE("[%" B_PRId32 "] %p->UnixFifo::Write(%p, %ld, %p, %" B_PRIdBIGTIME
		")\n", find_thread(NULL), this, vecs, vecCount, ancillaryData,
		timeout);

	if (IsWriteShutdown())
		RETURN_ERROR(UNIX_FIFO_SHUTDOWN);

	if (IsReadShutdown())
		RETURN_ERROR(EPIPE);

	UnixRequest request(vecs, vecCount, ancillaryData,
		(struct sockaddr_storage*)address);

	// Renga (F-58 batch 2, OBS Studio's O-19): a message (SOCK_SEQPACKET,
	// SOCK_DGRAM) is written whole or not at all, so one larger than the
	// receiver's whole buffer can never be written: EMSGSIZE at once, as
	// Linux and the BSDs answer, instead of waiting forever for room that
	// cannot come (or B_WOULD_BLOCK forever with MSG_DONTWAIT).
	if (_MessageTooLarge(request))
		RETURN_ERROR(EMSGSIZE);

	fWriters.Add(&request);
	fWriteRequested += request.TotalSize();

	status_t error = _Write(request, timeout);

	bool firstInQueue = fWriters.Head() == &request;
	fWriters.Remove(&request);
	fWriteRequested -= request.TotalSize();

	if (firstInQueue && !fWriters.IsEmpty() && fBuffer.Writable() > 0
			&& !IsWriteShutdown()) {
		// There's more space for writing, other writers, and we were first in
		// the queue. So we need to notify the others.
		fWriteCondition.NotifyAll();
	}

	if ((request.BytesTransferred() > 0
			|| (fType == UnixFifoType::Datagram && error == B_OK))
		&& !fReaders.IsEmpty() && !IsReadShutdown()) {
		// We've written something and there are readers. Notify them.
		fReadCondition.NotifyAll();
	}

	if (request.BytesTransferred() > 0) {
		if (request.BytesTransferred() > SSIZE_MAX)
			RETURN_ERROR(SSIZE_MAX);
		RETURN_ERROR((ssize_t)request.BytesTransferred());
	}

	RETURN_ERROR(error);
}


size_t
UnixFifo::Readable() const
{
	size_t readable = fBuffer.Readable();
	readable = (off_t)readable > fReadRequested ? readable - fReadRequested : 0;
	// Renga (F-58): a queued message of 0 bytes makes the socket readable
	// for select() and poll() (FIONREAD then says 1)
	if (readable == 0 && fReaders.IsEmpty() && fBuffer.HasMessage())
		readable = 1;
	return readable;
}


size_t
UnixFifo::Writable() const
{
	size_t writable = fBuffer.Writable();
	return (off_t)writable > fWriteRequested ? writable - fWriteRequested : 0;
}


status_t
UnixFifo::SetBufferCapacity(size_t capacity)
{
	// check against allowed minimal/maximal value
	if (capacity > UNIX_FIFO_MAXIMAL_CAPACITY)
		capacity = UNIX_FIFO_MAXIMAL_CAPACITY;
	else if (capacity < UNIX_FIFO_MINIMAL_CAPACITY)
		capacity = UNIX_FIFO_MINIMAL_CAPACITY;

	size_t oldCapacity = fBuffer.Capacity();
	if (capacity == oldCapacity)
		return B_OK;

	// set capacity
	status_t error = fBuffer.SetCapacity(capacity);
	if (error != B_OK)
		return error;

	// wake up waiting writers, if the capacity increased (and, F-58 batch
	// 2, O-19: if it decreased, so that a message that no longer fits gets
	// EMSGSIZE instead of waiting forever)
	if (!fWriters.IsEmpty() && !IsWriteShutdown())
		fWriteCondition.NotifyAll();

	return B_OK;
}


status_t
UnixFifo::_Read(UnixRequest& request, bigtime_t timeout)
{
	// wait for the request to reach the front of the queue
	if (fReaders.Head() != &request && timeout == 0)
		RETURN_ERROR(B_WOULD_BLOCK);

	while (fReaders.Head() != &request
		&& !(IsReadShutdown() && !fBuffer.HasMessage())) {
		ConditionVariableEntry entry;
		fReadCondition.Add(&entry);

		mutex_unlock(&fLock);
		status_t error = entry.Wait(B_ABSOLUTE_TIMEOUT | B_CAN_INTERRUPT,
			timeout);
		mutex_lock(&fLock);

		if (error != B_OK)
			RETURN_ERROR(error);
	}

	if (!fBuffer.HasMessage()) {
		if (IsReadShutdown())
			RETURN_ERROR(UNIX_FIFO_SHUTDOWN);

		if (IsWriteShutdown())
			RETURN_ERROR(0);

		if (timeout == 0)
			RETURN_ERROR(B_WOULD_BLOCK);
	}

	// wait for any data to become available
// TODO: Support low water marks!
	while (!fBuffer.HasMessage()
			&& !IsReadShutdown() && !IsWriteShutdown()) {
		ConditionVariableEntry entry;
		fReadCondition.Add(&entry);

		mutex_unlock(&fLock);
		status_t error = entry.Wait(B_ABSOLUTE_TIMEOUT | B_CAN_INTERRUPT,
			timeout);
		mutex_lock(&fLock);

		if (error != B_OK)
			RETURN_ERROR(error);
	}

	if (!fBuffer.HasMessage()) {
		if (IsReadShutdown())
			RETURN_ERROR(UNIX_FIFO_SHUTDOWN);
		if (IsWriteShutdown())
			RETURN_ERROR(0);
	}

	RETURN_ERROR(fBuffer.Read(request));
}


status_t
UnixFifo::_Write(UnixRequest& request, bigtime_t timeout)
{
	if (timeout == 0)
		RETURN_ERROR(_WriteNonBlocking(request));

	// wait for the request to reach the front of the queue
	while (fWriters.Head() != &request && !IsWriteShutdown()) {
		ConditionVariableEntry entry;
		fWriteCondition.Add(&entry);

		mutex_unlock(&fLock);
		status_t error = entry.Wait(B_ABSOLUTE_TIMEOUT | B_CAN_INTERRUPT,
			timeout);
		mutex_lock(&fLock);

		if (error != B_OK)
			RETURN_ERROR(error);
	}

	if (IsWriteShutdown())
		RETURN_ERROR(UNIX_FIFO_SHUTDOWN);

	if (IsReadShutdown())
		RETURN_ERROR(EPIPE);

	// Renga (F-58): a datagram of 0 bytes is a message too (SOCK_SEQPACKET
	// and SOCK_DGRAM); only a stream has nothing to do.
	if (request.TotalSize() == 0 && fType != UnixFifoType::Datagram)
		return 0;

	status_t error = B_OK;
	const size_t minimumWrite = _MinimumWritableSize(request);

	while (error == B_OK && (request.BytesRemaining() > 0
			|| fType == UnixFifoType::Datagram)) {
		// wait for any space to become available
		while (error == B_OK && fBuffer.Writable() < minimumWrite
				&& !IsWriteShutdown() && !IsReadShutdown()) {
			ConditionVariableEntry entry;
			fWriteCondition.Add(&entry);

			mutex_unlock(&fLock);
			error = entry.Wait(B_ABSOLUTE_TIMEOUT | B_CAN_INTERRUPT, timeout);
			mutex_lock(&fLock);

			if (error != B_OK)
				RETURN_ERROR(error);

			// F-58 batch 2 (O-19): the receiver may have made its buffer
			// smaller than the message meanwhile (SO_RCVBUF;
			// SetBufferCapacity() wakes us).
			if (_MessageTooLarge(request))
				RETURN_ERROR(EMSGSIZE);
		}

		if (IsWriteShutdown())
			RETURN_ERROR(UNIX_FIFO_SHUTDOWN);

		if (IsReadShutdown())
			RETURN_ERROR(EPIPE);

		// write as much as we can
		error = fBuffer.Write(request);

		// a datagram is written whole, at once
		if (fType == UnixFifoType::Datagram
			|| request.BytesTransferred() >= (ssize_t)minimumWrite)
			break;
	}

	RETURN_ERROR(error);
}


status_t
UnixFifo::_WriteNonBlocking(UnixRequest& request)
{
	// We need to be first in queue and space should be available right now,
	// otherwise we need to fail.
	if (fWriters.Head() != &request || fBuffer.Writable() < _MinimumWritableSize(request))
		RETURN_ERROR(B_WOULD_BLOCK);

	if (request.TotalSize() == 0 && fType != UnixFifoType::Datagram)
		return 0;

	// Write as much as we can.
	RETURN_ERROR(fBuffer.Write(request));
}


/*!	F-58 batch 2 (O-19): whether \a request is a message that does not fit
	into the buffer even when it is empty. Streams are written in parts and
	never are.
*/
bool
UnixFifo::_MessageTooLarge(const UnixRequest& request) const
{
	return fType == UnixFifoType::Datagram
		&& (uint64)request.TotalSize() > (uint64)fBuffer.Capacity();
}


size_t
UnixFifo::_MinimumWritableSize(const UnixRequest& request) const
{
	switch (fType) {
		case UnixFifoType::Datagram:
			// at least 1: Writable() is 0 when no more messages fit
			return request.TotalSize() > 0 ? request.TotalSize() : 1;
		case UnixFifoType::Stream:
		default:
			return 1;
	}
}

/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */


/*!	Binary compatibility for the socket copy constructors.

	Upstream Haiku made the socket classes non-copyable (6e8d1d0fc8) and
	removed their copy constructors from libbnetapi. Renga's ABI is
	add-only: programs built against the earlier headers keep the symbols.
	The constructors are private in the headers, so new code cannot use
	them.

	BSocket and BDatagramSocket behave as before: the copy gets its own
	descriptor (dup()) and the original's addresses and state. The secure
	sockets' copies never worked (they shared the original's SSL state);
	they now give an unconnected socket whose InitCheck() is
	B_NOT_SUPPORTED instead.
*/


#include <DatagramSocket.h>
#include <ProxySecureSocket.h>
#include <SecureSocket.h>
#include <Socket.h>

#include <errno.h>
#include <unistd.h>


#define COPY_SOCKET_STATE(other) \
	do { \
		fInitStatus = (other).fInitStatus; \
		fLocal = (other).fLocal; \
		fPeer = (other).fPeer; \
		fIsBound = (other).fIsBound; \
		fIsConnected = (other).fIsConnected; \
		fIsListening = (other).fIsListening; \
		fSocket = (other).fSocket >= 0 ? dup((other).fSocket) : -1; \
		if ((other).fSocket >= 0 && fSocket < 0) \
			fInitStatus = errno; \
	} while (false)


BSocket::BSocket(const BSocket& other)
	:
	BAbstractSocket()
{
	COPY_SOCKET_STATE(other);
}


BDatagramSocket::BDatagramSocket(const BDatagramSocket& other)
	:
	BAbstractSocket()
{
	COPY_SOCKET_STATE(other);
}


BSecureSocket::BSecureSocket(const BSecureSocket& other)
	:
	BSecureSocket()
{
	fInitStatus = B_NOT_SUPPORTED;
}


BProxySecureSocket::BProxySecureSocket(const BProxySecureSocket& other)
	:
	BSecureSocket(),
	fProxyAddress(other.fProxyAddress)
{
	fInitStatus = B_NOT_SUPPORTED;
}

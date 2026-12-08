/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */
#ifndef _NET_UNIX_CREDENTIALS_H
#define _NET_UNIX_CREDENTIALS_H


/*!	Renga (batch 16, roadmap F-27): the sender's credentials on AF_UNIX
	messages, as Linux's SO_PASSCRED and SCM_CREDENTIALS. Private to Renga
	(the renguin personality uses them for Linux programs); not part of
	Haiku's public socket API.

	A socket with SO_PASSCRED_PRIVATE (SOL_SOCKET, an int, 0 or 1) set gets,
	with every message sent to it afterwards, a control message
	SOL_SOCKET/SCM_CREDENTIALS_PRIVATE holding a struct ucred (<sys/socket.h>)
	with the sending team's id and effective user and group ids, filled in by
	the unix module at send time: the values cannot be forged. Messages sent
	before the option was set carry none. A stream read returns at most one
	such control message, and never joins writes with different
	credentials (fix/unix-creds-boundary, as Linux): the credentials belong
	to all of the data it returns. Data left over from a write that an
	earlier read began comes without credentials, and is not joined with
	a later write that has them. Accepted sockets inherit the option from
	the listening socket.
*/

#define SO_PASSCRED_PRIVATE		0x40001000
#define SCM_CREDENTIALS_PRIVATE	0x1001


#endif	// _NET_UNIX_CREDENTIALS_H

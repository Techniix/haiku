/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	The Pulse native protocol for pulse_server (docs/design/linux-audio.md).

	The command subset, the reply layouts and the stream rules follow
	PipeWire's module-protocol-pulse (pulse-server.c, stream.c, server.c at
	9badfb1aab321279029797b7881e4cb4e87e8493, MIT); the tag encoding,
	formats and buffer rules are adapted from it in protocol/. PulseAudio
	itself (LGPL) was a design reference only; none of its code is here.
*/


#include "PulseServer.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <new>

#include <PulseStreamIdentity.h>

#include "PulseStream.h"
#include "protocol/commands.h"
#include "protocol/defs.h"
#include "protocol/format.h"
#include "protocol/playback.h"
#include "protocol/volume.h"


const char* const kPulseServerSignature = RENGA_PULSE_SERVER_SIGNATURE;

static const char* const kSinkName = "renga";
static const char* const kSinkDescription = "Renga (Media Kit)";
static const char* const kDriver = "renga";

// the Pulse protocol's update modes (UPDATE_*_PROPLIST)
enum {
	UPDATE_SET = 0,
	UPDATE_MERGE = 1,
	UPDATE_REPLACE = 2
};

// _DoCommand(): the reply is sent later (DRAIN)
static const int kDeferred = 1;

static const size_t kReadChunk = 64 * 1024;
	// per client and loop iteration, so that one client cannot starve
	// the others


struct descriptor {
	uint32 length;
	uint32 channel;
	uint32 offset_hi;
	uint32 offset_lo;
	uint32 flags;
};


struct PulseServer::Client {
	int						fd;
	uint32					index;
	bool					authenticated;
	uint32					version;
	uint32					subscribed;
	struct props			props;

	struct descriptor		desc;
	uint32					inIndex;
	struct message			in;
	bool					haveFrame;

	std::deque<std::string>	out;
	size_t					outOffset;
	size_t					outBytes;
	bool					closing;

	std::map<uint32, PulseStream*> streams;
	uint32					nextChannel;

	Client(int _fd, uint32 _index)
		:
		fd(_fd),
		index(_index),
		authenticated(false),
		version(0),
		subscribed(0),
		inIndex(0),
		haveFrame(false),
		outOffset(0),
		outBytes(0),
		closing(false),
		nextChannel(0)
	{
		props_init(&props);
		message_init(&in);
		memset(&desc, 0, sizeof(desc));
	}

	~Client()
	{
		props_clear(&props);
		message_clear(&in);
	}

	const char* Name() const
	{
		const char* name = props_get(&props, "application.name");
		return name != NULL ? name : "unknown";
	}
};


PulseServer::PulseServer()
	:
	fListenFD(-1),
	fQuit(false),
	fWakePending(false),
	fNextClientIndex(1),
	fNextStreamIndex(1),
	fStreamCount(0),
	fSinkRate(48000),
	fCookie(0),
	fEnabled(NULL)
{
	fWakeUp[0] = fWakeUp[1] = -1;
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd < 0 || read(fd, &fCookie, sizeof(fCookie)) != sizeof(fCookie))
		fCookie = (uint32)system_time();
	if (fd >= 0)
		close(fd);
}


PulseServer::~PulseServer()
{
	while (!fClients.empty())
		_CloseClient(fClients.back());
	if (fListenFD >= 0)
		close(fListenFD);
	if (fWakeUp[0] >= 0) {
		close(fWakeUp[0]);
		close(fWakeUp[1]);
	}
}


status_t
PulseServer::Listen(const char* socketPath)
{
	if (pipe(fWakeUp) != 0)
		return errno;
	for (int i = 0; i < 2; i++) {
		fcntl(fWakeUp[i], F_SETFL, O_NONBLOCK);
		fcntl(fWakeUp[i], F_SETFD, FD_CLOEXEC);
	}

	fListenFD = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fListenFD < 0)
		return errno;
	fcntl(fListenFD, F_SETFD, FD_CLOEXEC);

	struct sockaddr_un address;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	if (strlcpy(address.sun_path, socketPath, sizeof(address.sun_path))
			>= sizeof(address.sun_path))
		return B_NAME_TOO_LONG;
	unlink(socketPath);
	if (bind(fListenFD, (struct sockaddr*)&address, sizeof(address)) != 0)
		return errno;
	chmod(socketPath, 0700);
	if (listen(fListenFD, 16) != 0)
		return errno;
	fcntl(fListenFD, F_SETFL, O_NONBLOCK);
	return B_OK;
}


void
PulseServer::SetSinkRate(uint32 rate)
{
	if (rate >= 8000 && rate <= RATE_MAX)
		fSinkRate = rate;
}


void
PulseServer::Quit()
{
	fQuit = true;
	char byte = 'q';
	if (fWakeUp[1] >= 0 && write(fWakeUp[1], &byte, 1) < 0) {
		// a full pipe wakes the loop as well
	}
}


void
PulseServer::Wake()
{
	if (fWakePending.exchange(true))
		return;
	char byte = 'w';
	if (write(fWakeUp[1], &byte, 1) < 0) {
		// non-blocking: a full pipe already wakes the loop
	}
}


void
PulseServer::Run()
{
	std::vector<struct pollfd> fds;
	while (!fQuit) {
		fds.clear();
		struct pollfd wake = { fWakeUp[0], POLLIN, 0 };
		struct pollfd listener = { fListenFD, POLLIN, 0 };
		fds.push_back(wake);
		fds.push_back(listener);
		for (size_t i = 0; i < fClients.size(); i++) {
			struct pollfd entry = { fClients[i]->fd, POLLIN, 0 };
			if (!fClients[i]->out.empty())
				entry.events |= POLLOUT;
			fds.push_back(entry);
		}

		if (poll(fds.data(), fds.size(), -1) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (fQuit)
			break;

		if ((fds[0].revents & POLLIN) != 0) {
			char buffer[64];
			while (read(fWakeUp[0], buffer, sizeof(buffer)) > 0)
				;
			fWakePending = false;
		}
		// the streams' events every time: cheap, and nothing is missed
		// when a wake-up came while the flag was still set
		_StreamEvents();

		// the clients that were polled (fds[2 + i] is fClients[i] as it
		// was before this iteration; new and closed ones come after)
		std::vector<Client*> polled(fClients);
		for (size_t i = 0; i < polled.size(); i++) {
			Client* client = polled[i];
			short revents = fds[2 + i].revents;
			bool ok = true;
			if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0)
				ok = _Read(client);
			if (ok && (revents & POLLOUT) != 0)
				ok = _Flush(client);
			if (!ok || client->closing)
				_CloseClient(client);
		}

		// and those a broadcast found not reading (_Queue())
		for (size_t i = fClients.size(); i-- > 0;) {
			if (fClients[i]->closing)
				_CloseClient(fClients[i]);
		}

		if ((fds[1].revents & POLLIN) != 0)
			_Accept();
	}
}


void
PulseServer::_Accept()
{
	while (true) {
		int fd = accept(fListenFD, NULL, NULL);
		if (fd < 0)
			return;
		fcntl(fd, F_SETFD, FD_CLOEXEC);
		// switched off (Renguin Manager, "linux_audio false"), or too
		// many: closed at once, so the client gives up without waiting
		// (libpulse: "Connection refused"; the program plays nothing)
		if ((fEnabled != NULL && !fEnabled())
			|| fClients.size() >= MAX_CLIENTS) {
			close(fd);
			continue;
		}
		fcntl(fd, F_SETFL, O_NONBLOCK);
		Client* client = new(std::nothrow) Client(fd, fNextClientIndex++);
		if (client == NULL) {
			close(fd);
			continue;
		}
		fClients.push_back(client);
	}
}


void
PulseServer::_CloseClient(Client* client)
{
	for (size_t i = 0; i < fClients.size(); i++) {
		if (fClients[i] == client) {
			fClients.erase(fClients.begin() + i);
			break;
		}
	}
	close(client->fd);
	std::map<uint32, PulseStream*>::iterator it = client->streams.begin();
	for (; it != client->streams.end(); it++) {
		uint32 index = it->second->Index();
		delete it->second;
		fStreamCount--;
		_Broadcast(SUBSCRIPTION_EVENT_SINK_INPUT | SUBSCRIPTION_EVENT_REMOVE,
			index);
	}
	bool announced = client->authenticated;
	uint32 index = client->index;
	delete client;
	if (announced) {
		_Broadcast(SUBSCRIPTION_EVENT_CLIENT | SUBSCRIPTION_EVENT_REMOVE,
			index);
	}
}


bool
PulseServer::_Read(Client* client)
{
	size_t total = 0;
	while (total < kReadChunk) {
		void* data;
		size_t size;
		if (client->inIndex < sizeof(client->desc)) {
			data = (uint8*)&client->desc + client->inIndex;
			size = sizeof(client->desc) - client->inIndex;
		} else {
			uint32 index = client->inIndex - sizeof(client->desc);
			data = client->in.data + index;
			size = client->in.length - index;
		}

		ssize_t bytes = recv(client->fd, data, size, 0);
		if (bytes == 0)
			return false;
		if (bytes < 0) {
			if (errno == EINTR)
				continue;
			return errno == EAGAIN || errno == EWOULDBLOCK;
		}
		client->inIndex += bytes;
		total += bytes;

		if (client->inIndex == sizeof(client->desc)) {
			// a frame's descriptor: every length is checked before
			// anything is allocated for it
			uint32 flags = ntohl(client->desc.flags);
			uint32 length = ntohl(client->desc.length);
			uint32 channel = ntohl(client->desc.channel);
			if ((flags & FLAG_SHMMASK) != 0)
				return false;
					// shared memory was not offered (AUTH)
			if (length == 0)
				return false;
			if (channel == 0xffffffff) {
				if (flags != 0 || length > MAX_PACKET_SIZE)
					return false;
			} else if (length > MAX_MEMBLOCK_SIZE)
				return false;
			if (message_reset(&client->in, length) < 0)
				return false;
		}
		if (client->inIndex >= sizeof(client->desc)
			&& client->inIndex == sizeof(client->desc) + client->in.length) {
			client->inIndex = 0;
			bool ok = ntohl(client->desc.channel) == 0xffffffff
				? _HandlePacket(client) : _HandleMemblock(client);
			if (!ok)
				return false;
			if (client->closing)
				return true;
		}
	}
	return true;
}


bool
PulseServer::_Flush(Client* client)
{
	while (!client->out.empty()) {
		std::string& front = client->out.front();
		ssize_t bytes = send(client->fd, front.data() + client->outOffset,
			front.size() - client->outOffset, MSG_NOSIGNAL);
			// a client gone away must not take the server with it
		if (bytes < 0) {
			if (errno == EINTR)
				continue;
			return errno == EAGAIN || errno == EWOULDBLOCK;
		}
		client->outOffset += bytes;
		client->outBytes -= bytes;
		if (client->outOffset == front.size()) {
			client->out.pop_front();
			client->outOffset = 0;
		}
	}
	return true;
}


bool
PulseServer::_HandlePacket(Client* client)
{
	struct message* m = &client->in;
	m->offset = 0;
	uint32 command, tag;
	if (message_get(m, TAG_U32, &command, TAG_U32, &tag, TAG_INVALID) < 0)
		return false;

	int result;
	if (!client->authenticated && command != COMMAND_AUTH)
		result = -ERR_ACCESS;
	else
		result = _DoCommand(client, command, tag, m);
	if (result < 0)
		_ReplyError(client, tag, -result);
	return true;
}


bool
PulseServer::_HandleMemblock(Client* client)
{
	uint32 channel = ntohl(client->desc.channel);
	uint32 flags = ntohl(client->desc.flags);
	int64 offset = (int64)(((uint64)ntohl(client->desc.offset_hi) << 32)
		| ntohl(client->desc.offset_lo));
	uint32 seekMode = flags & FLAG_SEEKMASK;
	if (seekMode > SEEK_RELATIVE_END)
		return false;

	std::map<uint32, PulseStream*>::iterator found
		= client->streams.find(channel);
	if (found == client->streams.end())
		return true;
			// a stream that was just deleted: ignored, as PipeWire does
	PulseStream* stream = found->second;
	size_t dropped = stream->Write(client->in.data, client->in.length,
		seekMode, offset);
	if (dropped > 0) {
		struct message* overflow = _NewCommand(COMMAND_OVERFLOW);
		if (overflow != NULL) {
			message_put(overflow, TAG_U32, channel, TAG_INVALID);
			_Queue(client, overflow);
		}
	}
	_SendRequest(client, stream);
	return true;
}


void
PulseServer::_StreamEvents()
{
	for (size_t i = 0; i < fClients.size(); i++) {
		Client* client = fClients[i];
		std::map<uint32, PulseStream*>::iterator it = client->streams.begin();
		for (; it != client->streams.end(); it++) {
			PulseStream* stream = it->second;
			int64 readIndex;
			if (stream->TakeUnderflow(&readIndex)) {
				struct message* m = _NewCommand(COMMAND_UNDERFLOW);
				if (m != NULL) {
					message_put(m, TAG_U32, stream->Channel(), TAG_INVALID);
					if (client->version >= 23)
						message_put(m, TAG_S64, readIndex, TAG_INVALID);
					_Queue(client, m);
				}
			}
			if (stream->TakeStarted() && client->version >= 13) {
				struct message* m = _NewCommand(COMMAND_STARTED);
				if (m != NULL) {
					message_put(m, TAG_U32, stream->Channel(), TAG_INVALID);
					_Queue(client, m);
				}
			}
			if (stream->TakeDrained() && stream->DrainTag() != ID_INVALID) {
				uint32 tag = stream->DrainTag();
				stream->ClearDrain();
				_ReplyAck(client, tag);
			}
			_SendRequest(client, stream);
		}
	}
}


// #pragma mark - replies


struct message*
PulseServer::_NewReply(uint32 tag)
{
	struct message* m = new(std::nothrow) struct message;
	if (m == NULL)
		return NULL;
	message_init(m);
	message_put(m, TAG_U32, (uint32)COMMAND_REPLY, TAG_U32, tag, TAG_INVALID);
	return m;
}


struct message*
PulseServer::_NewCommand(uint32 command)
{
	struct message* m = new(std::nothrow) struct message;
	if (m == NULL)
		return NULL;
	message_init(m);
	message_put(m, TAG_U32, command, TAG_U32, (uint32)-1, TAG_INVALID);
	return m;
}


void
PulseServer::_Queue(Client* client, struct message* m, uint32 channel)
{
	if (m->length > m->allocated) {
		// a write failed for lack of memory: the connection cannot go on
		client->closing = true;
	} else if (!client->closing) {
		struct descriptor desc;
		desc.length = htonl(m->length);
		desc.channel = htonl(channel);
		desc.offset_hi = 0;
		desc.offset_lo = 0;
		desc.flags = 0;
		std::string frame((const char*)&desc, sizeof(desc));
		frame.append((const char*)m->data, m->length);
		client->outBytes += frame.size();
		client->out.push_back(frame);
		// a client that does not read what it asked for is dropped
		// rather than allowed to fill the server's memory
		if (client->outBytes > MAX_CLIENT_BACKLOG)
			client->closing = true;
	}
	message_clear(m);
	delete m;
	// sent at once where the socket takes it; the rest when poll() says
	if (!client->closing && !_Flush(client))
		client->closing = true;
}


void
PulseServer::_ReplyAck(Client* client, uint32 tag)
{
	struct message* reply = _NewReply(tag);
	if (reply != NULL)
		_Queue(client, reply);
}


void
PulseServer::_ReplyError(Client* client, uint32 tag, uint32 error)
{
	struct message* m = new(std::nothrow) struct message;
	if (m == NULL)
		return;
	message_init(m);
	message_put(m, TAG_U32, (uint32)COMMAND_ERROR, TAG_U32, tag,
		TAG_U32, error, TAG_INVALID);
	_Queue(client, m);
}


void
PulseServer::_Broadcast(uint32 event, uint32 index)
{
	uint32 mask = 1u << (event & SUBSCRIPTION_EVENT_FACILITY_MASK);
	for (size_t i = 0; i < fClients.size(); i++) {
		Client* client = fClients[i];
		if ((client->subscribed & mask) == 0 || client->closing)
			continue;
		struct message* m = _NewCommand(COMMAND_SUBSCRIBE_EVENT);
		if (m == NULL)
			continue;
		message_put(m, TAG_U32, event, TAG_U32, index, TAG_INVALID);
		_Queue(client, m);
	}
}


void
PulseServer::_SendRequest(Client* client, PulseStream* stream)
{
	uint32 missing = playback_pop_missing(&stream->Buffer(),
		stream->Queued());
	if (missing == 0)
		return;
	struct message* m = _NewCommand(COMMAND_REQUEST);
	if (m == NULL)
		return;
	message_put(m, TAG_U32, stream->Channel(), TAG_U32, missing, TAG_INVALID);
	_Queue(client, m);
}


// #pragma mark - commands


int
PulseServer::_DoCommand(Client* client, uint32 command, uint32 tag,
	struct message* m)
{
	switch (command) {
		case COMMAND_AUTH:
			return _Auth(client, tag, m);
		case COMMAND_SET_CLIENT_NAME:
			return _SetClientName(client, tag, m);
		case COMMAND_GET_SERVER_INFO:
			return _GetServerInfo(client, tag);

		case COMMAND_GET_SINK_INFO:
		case COMMAND_GET_SOURCE_INFO:
		case COMMAND_GET_CLIENT_INFO:
		case COMMAND_GET_SINK_INPUT_INFO:
		case COMMAND_GET_SOURCE_OUTPUT_INFO:
		case COMMAND_GET_MODULE_INFO:
		case COMMAND_GET_CARD_INFO:
			return _GetInfo(client, command, tag, m);

		case COMMAND_GET_SINK_INFO_LIST:
		case COMMAND_GET_SOURCE_INFO_LIST:
		case COMMAND_GET_CLIENT_INFO_LIST:
		case COMMAND_GET_SINK_INPUT_INFO_LIST:
		case COMMAND_GET_SOURCE_OUTPUT_INFO_LIST:
		case COMMAND_GET_MODULE_INFO_LIST:
		case COMMAND_GET_CARD_INFO_LIST:
		case COMMAND_GET_SAMPLE_INFO_LIST:
			return _GetInfoList(client, command, tag);

		case COMMAND_LOOKUP_SINK:
		case COMMAND_LOOKUP_SOURCE:
			return _Lookup(client, command, tag, m);
		case COMMAND_SUBSCRIBE:
			return _Subscribe(client, tag, m);

		case COMMAND_CREATE_PLAYBACK_STREAM:
			return _CreatePlaybackStream(client, tag, m);
		case COMMAND_DELETE_PLAYBACK_STREAM:
			return _DeleteStream(client, tag, m);
		case COMMAND_CORK_PLAYBACK_STREAM:
		case COMMAND_FLUSH_PLAYBACK_STREAM:
		case COMMAND_TRIGGER_PLAYBACK_STREAM:
		case COMMAND_PREBUF_PLAYBACK_STREAM:
		case COMMAND_DRAIN_PLAYBACK_STREAM:
			return _StreamCommand(client, command, tag, m);
		case COMMAND_GET_PLAYBACK_LATENCY:
			return _GetPlaybackLatency(client, tag, m);
		case COMMAND_SET_PLAYBACK_STREAM_BUFFER_ATTR:
			return _SetBufferAttr(client, tag, m);
		case COMMAND_UPDATE_PLAYBACK_STREAM_PROPLIST:
		case COMMAND_UPDATE_CLIENT_PROPLIST:
			return _UpdateProplist(client, command, tag, m);
		case COMMAND_SET_PLAYBACK_STREAM_NAME:
			return _SetStreamName(client, tag, m);
		case COMMAND_SET_SINK_INPUT_VOLUME:
		case COMMAND_SET_SINK_INPUT_MUTE:
			return _SetSinkInputVolume(client, command, tag, m);

		// no capture until Renga's permission prompt (roadmap R10)
		case COMMAND_CREATE_RECORD_STREAM:
			return -ERR_ACCESS;

		default:
			// never a stall: everything else is answered at once
			return -ERR_NOTSUPPORTED;
	}
}


int
PulseServer::_Auth(Client* client, uint32 tag, struct message* m)
{
	uint32 version;
	const void* cookie;
	size_t length;
	if (message_get(m, TAG_U32, &version, TAG_ARBITRARY, &cookie, &length,
			TAG_INVALID) < 0) {
		return -ERR_PROTOCOL;
	}
	if ((version & PROTOCOL_VERSION_MASK) < 8)
		return -ERR_VERSION;
	if (length != NATIVE_COOKIE_LENGTH)
		return -ERR_INVALID;
	// The socket is in the user's own 0700 runtime directory, which is
	// the access check; the cookie is not compared (as PipeWire).
	if ((version & PROTOCOL_VERSION_MASK) >= 13)
		version &= PROTOCOL_VERSION_MASK;
	client->version = version;
	client->authenticated = true;

	// shared memory and memfd are not offered (no FLAG_SHM* bits): the
	// client sends its audio inline in memblock frames
	struct message* reply = _NewReply(tag);
	if (reply == NULL)
		return -ERR_INTERNAL;
	message_put(reply, TAG_U32, (uint32)PROTOCOL_VERSION, TAG_INVALID);
	_Queue(client, reply);
	return 0;
}


int
PulseServer::_SetClientName(Client* client, uint32 tag, struct message* m)
{
	bool first = props_get(&client->props, "application.name") == NULL
		&& client->props.n_items == 0;
	if (client->version < 13) {
		const char* name;
		if (message_get(m, TAG_STRING, &name, TAG_INVALID) < 0)
			return -ERR_PROTOCOL;
		if (name != NULL)
			props_set(&client->props, "application.name", name);
	} else {
		struct props props;
		props_init(&props);
		int result = message_get(m, TAG_PROPLIST, &props, TAG_INVALID);
		if (result >= 0)
			props_update(&client->props, &props);
		props_clear(&props);
		if (result < 0)
			return -ERR_PROTOCOL;
	}

	struct message* reply = _NewReply(tag);
	if (reply == NULL)
		return -ERR_INTERNAL;
	if (client->version >= 13)
		message_put(reply, TAG_U32, client->index, TAG_INVALID);
	_Queue(client, reply);
	_Broadcast(SUBSCRIPTION_EVENT_CLIENT | (first ? SUBSCRIPTION_EVENT_NEW
		: SUBSCRIPTION_EVENT_CHANGE), client->index);
	return 0;
}


int
PulseServer::_GetServerInfo(Client* client, uint32 tag)
{
	char host[256] = "localhost";
	gethostname(host, sizeof(host) - 1);
	struct passwd* user = getpwuid(getuid());

	struct sample_spec spec = { SAMPLE_FLOAT32LE, fSinkRate, 2 };
	struct channel_map map;
	channel_map_default(&map, 2);

	struct message* reply = _NewReply(tag);
	if (reply == NULL)
		return -ERR_INTERNAL;
	message_put(reply,
		TAG_STRING, "PulseAudio (on Renga Media Kit)",
		TAG_STRING, "15.0.0",
		TAG_STRING, user != NULL ? user->pw_name : "user",
		TAG_STRING, host,
		TAG_SAMPLE_SPEC, &spec,
		TAG_STRING, kSinkName,		/* default sink name */
		TAG_STRING, NULL,			/* default source name: none */
		TAG_U32, fCookie,
		TAG_INVALID);
	if (client->version >= 15)
		message_put(reply, TAG_CHANNEL_MAP, &map, TAG_INVALID);
	_Queue(client, reply);
	return 0;
}


static bool
is_our_sink(uint32 index, const char* name)
{
	if (name != NULL) {
		return strcmp(name, kSinkName) == 0
			|| strcmp(name, DEFAULT_SINK) == 0;
	}
	return index == 0 || index == ID_INVALID;
}


void
PulseServer::_FillSink(Client* client, struct message* m)
{
	struct sample_spec spec = { SAMPLE_FLOAT32LE, fSinkRate, 2 };
	struct channel_map map;
	channel_map_default(&map, 2);
	struct volume volume;
	volume_make(&volume, 2);

	message_put(m,
		TAG_U32, 0u,					/* sink index */
		TAG_STRING, kSinkName,
		TAG_STRING, kSinkDescription,
		TAG_SAMPLE_SPEC, &spec,
		TAG_CHANNEL_MAP, &map,
		TAG_U32, ID_INVALID,			/* module index */
		TAG_CVOLUME, &volume,
		TAG_BOOLEAN, false,				/* muted */
		TAG_U32, ID_INVALID,			/* monitor source index */
		TAG_STRING, NULL,				/* monitor source name */
		TAG_USEC, (uint64)0,			/* latency */
		TAG_STRING, kDriver,
		TAG_U32, (uint32)(SINK_LATENCY | SINK_HARDWARE),
		TAG_INVALID);
	if (client->version >= 13) {
		struct props props;
		props_init(&props);
		props_set(&props, "device.description", kSinkDescription);
		props_set(&props, "device.class", "sound");
		props_set(&props, "device.api", "renga");
		props_set(&props, "node.name", kSinkName);
		message_put(m,
			TAG_PROPLIST, &props,
			TAG_USEC, (uint64)0,		/* requested latency */
			TAG_INVALID);
		props_clear(&props);
	}
	if (client->version >= 15) {
		message_put(m,
			TAG_VOLUME, 1.0,			/* base volume */
			TAG_U32, (uint32)(fStreamCount > 0 ? STATE_RUNNING : STATE_IDLE),
			TAG_U32, 65537u,			/* n_volume_steps */
			TAG_U32, ID_INVALID,		/* card index */
			TAG_INVALID);
	}
	if (client->version >= 16) {
		message_put(m,
			TAG_U32, 0u,				/* n_ports */
			TAG_STRING, NULL,			/* active port name */
			TAG_INVALID);
	}
	if (client->version >= 21) {
		// one PCM format without properties: any PCM format
		struct props empty;
		props_init(&empty);
		struct format_info info = { ENCODING_PCM, &empty };
		message_put(m,
			TAG_U8, 1,
			TAG_FORMAT_INFO, &info,
			TAG_INVALID);
	}
}


void
PulseServer::_FillClient(Client* client, struct message* m, Client* about)
{
	message_put(m,
		TAG_U32, about->index,
		TAG_STRING, about->Name(),
		TAG_U32, ID_INVALID,			/* module index */
		TAG_STRING, kDriver,
		TAG_INVALID);
	if (client->version >= 13)
		message_put(m, TAG_PROPLIST, &about->props, TAG_INVALID);
}


void
PulseServer::_FillSinkInput(Client* client, struct message* m, Client* owner,
	PulseStream* stream)
{
	const char* name = props_get(&stream->Props(), "media.name");
	struct sample_spec spec = stream->Spec();
	struct channel_map map = stream->Map();
	struct volume volume = stream->Volume();
	if (volume.channels != spec.channels) {
		float value = volume.channels > 0 ? volume.values[0] : 1.0f;
		volume.channels = spec.channels;
		for (uint8 i = 0; i < spec.channels; i++)
			volume.values[i] = value;
	}

	message_put(m,
		TAG_U32, stream->Index(),
		TAG_STRING, name != NULL ? name : "Playback",
		TAG_U32, ID_INVALID,			/* module index */
		TAG_U32, owner->index,			/* client index */
		TAG_U32, 0u,					/* sink index */
		TAG_SAMPLE_SPEC, &spec,
		TAG_CHANNEL_MAP, &map,
		TAG_CVOLUME, &volume,
		TAG_USEC, (uint64)0,			/* latency */
		TAG_USEC, (uint64)stream->Latency(),	/* sink latency */
		TAG_STRING, "renga",			/* resample method */
		TAG_STRING, kDriver,
		TAG_INVALID);
	if (client->version >= 11)
		message_put(m, TAG_BOOLEAN, stream->IsMuted(), TAG_INVALID);
	if (client->version >= 13) {
		// the stream's properties and its application's
		struct props props;
		props_init(&props);
		props_update(&props, &stream->Props());
		for (unsigned i = 0; i < owner->props.n_items; i++) {
			if (strncmp(owner->props.items[i].key, "application.", 12) == 0
				&& props_get(&props, owner->props.items[i].key) == NULL) {
				props_set(&props, owner->props.items[i].key,
					owner->props.items[i].value);
			}
		}
		message_put(m, TAG_PROPLIST, &props, TAG_INVALID);
		props_clear(&props);
	}
	if (client->version >= 19)
		message_put(m, TAG_BOOLEAN, stream->IsCorked(), TAG_INVALID);
	if (client->version >= 20) {
		message_put(m,
			TAG_BOOLEAN, true,			/* has volume */
			TAG_BOOLEAN, true,			/* volume writable */
			TAG_INVALID);
	}
	if (client->version >= 21) {
		struct format_info info;
		if (format_info_from_spec(&info, &spec, &map) == 0)
			message_put(m, TAG_FORMAT_INFO, &info, TAG_INVALID);
		else {
			struct props empty;
			props_init(&empty);
			struct format_info pcm = { ENCODING_PCM, &empty };
			message_put(m, TAG_FORMAT_INFO, &pcm, TAG_INVALID);
		}
		format_info_clear(&info);
	}
}


PulseStream*
PulseServer::_FindStream(uint32 index, Client** _owner)
{
	for (size_t i = 0; i < fClients.size(); i++) {
		std::map<uint32, PulseStream*>::iterator it
			= fClients[i]->streams.begin();
		for (; it != fClients[i]->streams.end(); it++) {
			if (it->second->Index() == index) {
				if (_owner != NULL)
					*_owner = fClients[i];
				return it->second;
			}
		}
	}
	return NULL;
}


int
PulseServer::_GetInfo(Client* client, uint32 command, uint32 tag,
	struct message* m)
{
	uint32 index;
	const char* name = NULL;
	if (message_get(m, TAG_U32, &index, TAG_INVALID) < 0)
		return -ERR_PROTOCOL;
	if (command == COMMAND_GET_SINK_INFO || command == COMMAND_GET_SOURCE_INFO
		|| command == COMMAND_GET_CARD_INFO) {
		if (message_get(m, TAG_STRING, &name, TAG_INVALID) < 0)
			return -ERR_PROTOCOL;
		if (index != ID_INVALID && name != NULL)
			return -ERR_INVALID;
	}

	struct message* reply = NULL;
	switch (command) {
		case COMMAND_GET_SINK_INFO:
			if (!is_our_sink(index, name))
				return -ERR_NOENTITY;
			reply = _NewReply(tag);
			if (reply != NULL)
				_FillSink(client, reply);
			break;
		case COMMAND_GET_CLIENT_INFO:
			for (size_t i = 0; i < fClients.size(); i++) {
				if (fClients[i]->index != index)
					continue;
				reply = _NewReply(tag);
				if (reply != NULL)
					_FillClient(client, reply, fClients[i]);
				break;
			}
			if (reply == NULL)
				return -ERR_NOENTITY;
			break;
		case COMMAND_GET_SINK_INPUT_INFO:
		{
			Client* owner;
			PulseStream* stream = _FindStream(index, &owner);
			if (stream == NULL)
				return -ERR_NOENTITY;
			reply = _NewReply(tag);
			if (reply != NULL)
				_FillSinkInput(client, reply, owner, stream);
			break;
		}
		default:
			// no sources, source outputs, modules or cards
			return -ERR_NOENTITY;
	}
	if (reply == NULL)
		return -ERR_INTERNAL;
	_Queue(client, reply);
	return 0;
}


int
PulseServer::_GetInfoList(Client* client, uint32 command, uint32 tag)
{
	struct message* reply = _NewReply(tag);
	if (reply == NULL)
		return -ERR_INTERNAL;
	switch (command) {
		case COMMAND_GET_SINK_INFO_LIST:
			_FillSink(client, reply);
			break;
		case COMMAND_GET_CLIENT_INFO_LIST:
			for (size_t i = 0; i < fClients.size(); i++) {
				if (fClients[i]->authenticated)
					_FillClient(client, reply, fClients[i]);
			}
			break;
		case COMMAND_GET_SINK_INPUT_INFO_LIST:
			for (size_t i = 0; i < fClients.size(); i++) {
				std::map<uint32, PulseStream*>::iterator it
					= fClients[i]->streams.begin();
				for (; it != fClients[i]->streams.end(); it++)
					_FillSinkInput(client, reply, fClients[i], it->second);
			}
			break;
		default:
			// sources (no recording), source outputs, modules, cards and
			// samples: none, an empty list
			break;
	}
	_Queue(client, reply);
	return 0;
}


int
PulseServer::_Lookup(Client* client, uint32 command, uint32 tag,
	struct message* m)
{
	const char* name;
	if (message_get(m, TAG_STRING, &name, TAG_INVALID) < 0)
		return -ERR_PROTOCOL;
	if (command != COMMAND_LOOKUP_SINK || !is_our_sink(ID_INVALID, name))
		return -ERR_NOENTITY;
	struct message* reply = _NewReply(tag);
	if (reply == NULL)
		return -ERR_INTERNAL;
	message_put(reply, TAG_U32, 0u, TAG_INVALID);
	_Queue(client, reply);
	return 0;
}


int
PulseServer::_Subscribe(Client* client, uint32 tag, struct message* m)
{
	uint32 mask;
	if (message_get(m, TAG_U32, &mask, TAG_INVALID) < 0)
		return -ERR_PROTOCOL;
	if ((mask & ~(uint32)SUBSCRIPTION_MASK_ALL) != 0)
		return -ERR_INVALID;
	client->subscribed = mask;
	_ReplyAck(client, tag);
	return 0;
}


static bool
supported_format(uint32 format)
{
	switch (format) {
		case SAMPLE_U8:
		case SAMPLE_S16LE:
		case SAMPLE_S24LE:
		case SAMPLE_S24_32LE:
		case SAMPLE_S32LE:
		case SAMPLE_FLOAT32LE:
			return true;
		default:
			return false;
	}
}


/*!	The sound player's name, which the system mixer reads to give the
	stream its application (AudioMixer::_IdentifyApplication(), only for
	producers of this server's team): "pulse:<binary>/<name>", at most
	B_MEDIA_NAME_LENGTH - 1 bytes; <binary> is the program's file name
	(application.process.binary) in letters, digits and "._+-" (it becomes
	application/x-vnd.Renga-linux-<binary>), <name> its application.name.
	PulseStreamIdentity.h; PORTING.md, "Per-application audio, routing and
	loopback".
*/
std::string
PulseServer::_PlayerName(Client* client)
{
	const char* binary = props_get(&client->props,
		"application.process.binary");
	const char* name = props_get(&client->props, "application.name");
	std::string cleanBinary;
	if (binary != NULL) {
		const char* slash = strrchr(binary, '/');
		if (slash != NULL)
			binary = slash + 1;
		for (const char* c = binary; *c != '\0' && cleanBinary.size() < 24;
				c++) {
			if ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z')
				|| (*c >= '0' && *c <= '9') || *c == '.' || *c == '_'
				|| *c == '+' || *c == '-') {
				cleanBinary += *c;
			}
		}
	}
	if (cleanBinary.empty())
		cleanBinary = "unknown";
	std::string result = RENGA_PULSE_STREAM_PREFIX + cleanBinary + "/";
	std::string cleanName;
	for (const char* c = name != NULL ? name : cleanBinary.c_str();
			*c != '\0'; c++) {
		if ((unsigned char)*c >= 0x20)
			cleanName += *c;
	}
	size_t room = B_MEDIA_NAME_LENGTH - 1 - result.size();
	if (cleanName.size() > room) {
		// cut at a UTF-8 character boundary
		size_t cut = room;
		while (cut > 0 && ((unsigned char)cleanName[cut] & 0xc0) == 0x80)
			cut--;
		cleanName.resize(cut);
	}
	return result + cleanName;
}


int
PulseServer::_CreatePlaybackStream(Client* client, uint32 tag,
	struct message* m)
{
	const char* name = NULL;
	const char* sinkName = NULL;
	struct sample_spec spec;
	struct channel_map map;
	uint32 sinkIndex, syncID;
	struct buffer_attr attr;
	memset(&attr, 0, sizeof(attr));
	bool corked = false, noRemap = false, noRemix = false, fixFormat = false,
		fixRate = false, fixChannels = false, noMove = false,
		variableRate = false, muted = false, adjustLatency = false,
		earlyRequests = false, dontInhibit = false, volumeSet = true,
		mutedSet = false, failOnSuspend = false, relativeVolume = false,
		passthrough = false;
	struct volume volume;
	uint8 formatCount = 0;

	if (client->version < 13) {
		if (message_get(m, TAG_STRING, &name, TAG_INVALID) < 0
			|| name == NULL) {
			return -ERR_PROTOCOL;
		}
	}
	if (message_get(m,
			TAG_SAMPLE_SPEC, &spec,
			TAG_CHANNEL_MAP, &map,
			TAG_U32, &sinkIndex,
			TAG_STRING, &sinkName,
			TAG_U32, &attr.maxlength,
			TAG_BOOLEAN, &corked,
			TAG_U32, &attr.tlength,
			TAG_U32, &attr.prebuf,
			TAG_U32, &attr.minreq,
			TAG_U32, &syncID,
			TAG_CVOLUME, &volume,
			TAG_INVALID) < 0) {
		return -ERR_PROTOCOL;
	}
	if (sinkIndex != ID_INVALID && sinkName != NULL)
		return -ERR_INVALID;
	if (client->version >= 12) {
		if (message_get(m,
				TAG_BOOLEAN, &noRemap,
				TAG_BOOLEAN, &noRemix,
				TAG_BOOLEAN, &fixFormat,
				TAG_BOOLEAN, &fixRate,
				TAG_BOOLEAN, &fixChannels,
				TAG_BOOLEAN, &noMove,
				TAG_BOOLEAN, &variableRate,
				TAG_INVALID) < 0) {
			return -ERR_PROTOCOL;
		}
	}

	struct props props;
	props_init(&props);
	int result = 0;
	if (client->version >= 13) {
		if (message_get(m,
				TAG_BOOLEAN, &muted,
				TAG_BOOLEAN, &adjustLatency,
				TAG_PROPLIST, &props,
				TAG_INVALID) < 0) {
			result = -ERR_PROTOCOL;
		}
	}
	if (result == 0 && client->version >= 14) {
		if (message_get(m,
				TAG_BOOLEAN, &volumeSet,
				TAG_BOOLEAN, &earlyRequests,
				TAG_INVALID) < 0) {
			result = -ERR_PROTOCOL;
		}
	}
	if (result == 0 && client->version >= 15) {
		if (message_get(m,
				TAG_BOOLEAN, &mutedSet,
				TAG_BOOLEAN, &dontInhibit,
				TAG_BOOLEAN, &failOnSuspend,
				TAG_INVALID) < 0) {
			result = -ERR_PROTOCOL;
		}
	}
	if (result == 0 && client->version >= 17) {
		if (message_get(m, TAG_BOOLEAN, &relativeVolume, TAG_INVALID) < 0)
			result = -ERR_PROTOCOL;
	}
	if (result == 0 && client->version >= 18) {
		if (message_get(m, TAG_BOOLEAN, &passthrough, TAG_INVALID) < 0)
			result = -ERR_PROTOCOL;
	}
	bool haveFormat = false;
	struct sample_spec formatSpec;
	struct channel_map formatMap;
	if (result == 0 && client->version >= 21) {
		if (message_get(m, TAG_U8, &formatCount, TAG_INVALID) < 0)
			result = -ERR_PROTOCOL;
		for (uint8 i = 0; result == 0 && i < formatCount; i++) {
			struct format_info info;
			if (message_get(m, TAG_FORMAT_INFO, &info, TAG_INVALID) < 0) {
				result = -ERR_PROTOCOL;
				break;
			}
			struct sample_spec candidate;
			struct channel_map candidateMap;
			if (!haveFormat && format_info_to_spec(&info, &candidate,
					&candidateMap) == 0
				&& supported_format(candidate.format)) {
				formatSpec = candidate;
				formatMap = candidateMap;
				haveFormat = true;
			}
			format_info_clear(&info);
		}
	}
	if (result != 0) {
		props_clear(&props);
		return result;
	}

	// the format: the sample spec, or the first PCM format offered
	if (!sample_spec_valid(&spec) && haveFormat) {
		spec = formatSpec;
		map = formatMap;
	}
	if (fixFormat)
		spec.format = SAMPLE_FLOAT32LE;
	if (fixRate)
		spec.rate = fSinkRate;
	if (fixChannels) {
		spec.channels = 2;
		channel_map_default(&map, 2);
	}
	if (passthrough || !sample_spec_valid(&spec)) {
		props_clear(&props);
		return -ERR_INVALID;
	}
	if (!supported_format(spec.format) || spec.channels > 8) {
		props_clear(&props);
		return -ERR_NOTSUPPORTED;
	}
	if (!channel_map_valid(&map) || map.channels != spec.channels)
		channel_map_default(&map, spec.channels);

	if (client->streams.size() >= MAX_STREAMS_PER_CLIENT
		|| fStreamCount >= MAX_STREAMS) {
		props_clear(&props);
		return -ERR_BUSY;
	}

	uint32 channel = client->nextChannel;
	while (client->streams.find(channel) != client->streams.end())
		channel++;
	client->nextChannel = channel + 1;

	PulseStream* stream = new(std::nothrow) PulseStream(this, channel,
		fNextStreamIndex, spec, map);
	if (stream == NULL) {
		props_clear(&props);
		return -ERR_INTERNAL;
	}
	props_update(&stream->Props(), &props);
	props_clear(&props);
	if (name != NULL)
		props_set(&stream->Props(), "media.name", name);

	struct playback_buffer& buffer = stream->Buffer();
	buffer.adjust_latency = adjustLatency;
	buffer.early_requests = earlyRequests;
	uint64 latency = playback_set_buffer_attr(&buffer, &attr);
	stream->BufferAttrChanged();
	stream->SetCorked(corked);
	if (volumeSet && volume.channels > 0)
		stream->SetVolume(volume);
	if (mutedSet || (client->version < 15 && muted))
		stream->SetMuted(muted);

	bigtime_t sinkLatency = 0;
	status_t status = stream->Start(_PlayerName(client).c_str(),
		&sinkLatency);
	if (status != B_OK) {
		// the Media Kit is not there (media_server down): refused at
		// once; the program plays nothing, as without this server
		fprintf(stderr, "pulse_server: %s: no sound player: %s\n",
			client->Name(), strerror(status));
		delete stream;
		return -ERR_IO;
	}
	fNextStreamIndex++;
	fStreamCount++;
	client->streams[channel] = stream;

	uint32 missing = playback_pop_missing(&buffer, 0);

	struct message* reply = _NewReply(tag);
	if (reply == NULL)
		return -ERR_INTERNAL;
	message_put(reply,
		TAG_U32, channel,
		TAG_U32, stream->Index(),
		TAG_U32, missing,
		TAG_INVALID);
	if (client->version >= 9) {
		message_put(reply,
			TAG_U32, buffer.attr.maxlength,
			TAG_U32, buffer.attr.tlength,
			TAG_U32, buffer.attr.prebuf,
			TAG_U32, buffer.attr.minreq,
			TAG_INVALID);
	}
	if (client->version >= 12) {
		message_put(reply,
			TAG_SAMPLE_SPEC, &spec,
			TAG_CHANNEL_MAP, &map,
			TAG_U32, 0u,				/* sink index */
			TAG_STRING, kSinkName,
			TAG_BOOLEAN, false,			/* sink suspended */
			TAG_INVALID);
	}
	if (client->version >= 13)
		message_put(reply, TAG_USEC, latency, TAG_INVALID);
	if (client->version >= 21) {
		struct format_info info;
		if (format_info_from_spec(&info, &spec, &map) == 0)
			message_put(reply, TAG_FORMAT_INFO, &info, TAG_INVALID);
		format_info_clear(&info);
	}
	_Queue(client, reply);
	_Broadcast(SUBSCRIPTION_EVENT_SINK_INPUT | SUBSCRIPTION_EVENT_NEW,
		stream->Index());
	return 0;
}


int
PulseServer::_DeleteStream(Client* client, uint32 tag, struct message* m)
{
	uint32 channel;
	if (message_get(m, TAG_U32, &channel, TAG_INVALID) < 0)
		return -ERR_PROTOCOL;
	std::map<uint32, PulseStream*>::iterator found
		= client->streams.find(channel);
	if (found == client->streams.end())
		return -ERR_NOENTITY;
	PulseStream* stream = found->second;
	if (stream->DrainTag() != ID_INVALID)
		_ReplyError(client, stream->DrainTag(), ERR_NOENTITY);
	uint32 index = stream->Index();
	client->streams.erase(found);
	delete stream;
	fStreamCount--;
	_ReplyAck(client, tag);
	_Broadcast(SUBSCRIPTION_EVENT_SINK_INPUT | SUBSCRIPTION_EVENT_REMOVE,
		index);
	return 0;
}


int
PulseServer::_StreamCommand(Client* client, uint32 command, uint32 tag,
	struct message* m)
{
	uint32 channel;
	bool cork = false;
	if (message_get(m, TAG_U32, &channel, TAG_INVALID) < 0)
		return -ERR_PROTOCOL;
	if (command == COMMAND_CORK_PLAYBACK_STREAM
		&& message_get(m, TAG_BOOLEAN, &cork, TAG_INVALID) < 0) {
		return -ERR_PROTOCOL;
	}
	std::map<uint32, PulseStream*>::iterator found
		= client->streams.find(channel);
	if (found == client->streams.end())
		return -ERR_NOENTITY;
	PulseStream* stream = found->second;
	struct playback_buffer& buffer = stream->Buffer();

	switch (command) {
		case COMMAND_CORK_PLAYBACK_STREAM:
			stream->SetCorked(cork);
			_Broadcast(SUBSCRIPTION_EVENT_SINK_INPUT
				| SUBSCRIPTION_EVENT_CHANGE, stream->Index());
			break;
		case COMMAND_FLUSH_PLAYBACK_STREAM:
			stream->Flush();
			break;
		case COMMAND_TRIGGER_PLAYBACK_STREAM:
			buffer.in_prebuf = false;
			break;
		case COMMAND_PREBUF_PLAYBACK_STREAM:
			if (buffer.attr.prebuf > 0)
				buffer.in_prebuf = true;
			break;
		case COMMAND_DRAIN_PLAYBACK_STREAM:
			if (stream->DrainTag() != ID_INVALID)
				return -ERR_BADSTATE;
			stream->SetDraining(tag);
			_SendRequest(client, stream);
			return kDeferred;
				// answered when the queue ran empty (_StreamEvents())
	}
	_ReplyAck(client, tag);
	_SendRequest(client, stream);
	return 0;
}


int
PulseServer::_GetPlaybackLatency(Client* client, uint32 tag,
	struct message* m)
{
	uint32 channel;
	struct timeval tv;
	if (message_get(m, TAG_U32, &channel, TAG_TIMEVAL, &tv,
			TAG_INVALID) < 0) {
		return -ERR_PROTOCOL;
	}
	std::map<uint32, PulseStream*>::iterator found
		= client->streams.find(channel);
	if (found == client->streams.end())
		return -ERR_NOENTITY;
	PulseStream* stream = found->second;

	struct timeval now;
	gettimeofday(&now, NULL);
	struct message* reply = _NewReply(tag);
	if (reply == NULL)
		return -ERR_INTERNAL;
	// the sink's latency: from the moment the sound player's callback
	// took the data until the sound card plays it; the queued bytes the
	// client works out from the two indexes (as with PulseAudio)
	message_put(reply,
		TAG_USEC, (uint64)stream->Latency(),
		TAG_USEC, (uint64)0,
		TAG_BOOLEAN, stream->IsPlaying(),
		TAG_TIMEVAL, &tv,
		TAG_TIMEVAL, &now,
		TAG_S64, stream->WriteIndex(),
		TAG_S64, stream->ReadIndex(),
		TAG_INVALID);
	if (client->version >= 13) {
		message_put(reply,
			TAG_U64, stream->UnderrunFor(),
			TAG_U64, stream->PlayingFor(),
			TAG_INVALID);
	}
	_Queue(client, reply);
	return 0;
}


int
PulseServer::_SetBufferAttr(Client* client, uint32 tag, struct message* m)
{
	uint32 channel;
	struct buffer_attr attr;
	memset(&attr, 0, sizeof(attr));
	bool adjustLatency = false, earlyRequests = false;
	if (message_get(m,
			TAG_U32, &channel,
			TAG_U32, &attr.maxlength,
			TAG_U32, &attr.tlength,
			TAG_U32, &attr.prebuf,
			TAG_U32, &attr.minreq,
			TAG_INVALID) < 0) {
		return -ERR_PROTOCOL;
	}
	if (client->version >= 13
		&& message_get(m, TAG_BOOLEAN, &adjustLatency, TAG_INVALID) < 0) {
		return -ERR_PROTOCOL;
	}
	if (client->version >= 14
		&& message_get(m, TAG_BOOLEAN, &earlyRequests, TAG_INVALID) < 0) {
		return -ERR_PROTOCOL;
	}
	std::map<uint32, PulseStream*>::iterator found
		= client->streams.find(channel);
	if (found == client->streams.end())
		return -ERR_NOENTITY;
	PulseStream* stream = found->second;
	struct playback_buffer& buffer = stream->Buffer();
	buffer.adjust_latency = adjustLatency;
	buffer.early_requests = earlyRequests;
	uint64 latency = playback_set_buffer_attr(&buffer, &attr);
	stream->BufferAttrChanged();

	struct message* reply = _NewReply(tag);
	if (reply == NULL)
		return -ERR_INTERNAL;
	message_put(reply,
		TAG_U32, buffer.attr.maxlength,
		TAG_U32, buffer.attr.tlength,
		TAG_U32, buffer.attr.prebuf,
		TAG_U32, buffer.attr.minreq,
		TAG_INVALID);
	if (client->version >= 13)
		message_put(reply, TAG_USEC, latency, TAG_INVALID);
	_Queue(client, reply);
	_SendRequest(client, stream);
	return 0;
}


static void
update_props(struct props* to, struct props* from, uint32 mode)
{
	if (mode == UPDATE_SET)
		props_clear(to);
	for (unsigned i = 0; i < from->n_items; i++) {
		if (mode == UPDATE_MERGE && props_get(to, from->items[i].key) != NULL)
			continue;
		props_set(to, from->items[i].key, from->items[i].value);
	}
}


int
PulseServer::_UpdateProplist(Client* client, uint32 command, uint32 tag,
	struct message* m)
{
	uint32 channel = ID_INVALID, mode;
	if (command == COMMAND_UPDATE_PLAYBACK_STREAM_PROPLIST
		&& message_get(m, TAG_U32, &channel, TAG_INVALID) < 0) {
		return -ERR_PROTOCOL;
	}
	struct props props;
	props_init(&props);
	if (message_get(m, TAG_U32, &mode, TAG_PROPLIST, &props,
			TAG_INVALID) < 0 || mode > UPDATE_REPLACE) {
		props_clear(&props);
		return -ERR_PROTOCOL;
	}
	if (command == COMMAND_UPDATE_PLAYBACK_STREAM_PROPLIST) {
		std::map<uint32, PulseStream*>::iterator found
			= client->streams.find(channel);
		if (found == client->streams.end()) {
			props_clear(&props);
			return -ERR_NOENTITY;
		}
		update_props(&found->second->Props(), &props, mode);
		_Broadcast(SUBSCRIPTION_EVENT_SINK_INPUT | SUBSCRIPTION_EVENT_CHANGE,
			found->second->Index());
	} else {
		update_props(&client->props, &props, mode);
		_Broadcast(SUBSCRIPTION_EVENT_CLIENT | SUBSCRIPTION_EVENT_CHANGE,
			client->index);
	}
	props_clear(&props);
	_ReplyAck(client, tag);
	return 0;
}


int
PulseServer::_SetStreamName(Client* client, uint32 tag, struct message* m)
{
	uint32 channel;
	const char* name;
	if (message_get(m, TAG_U32, &channel, TAG_STRING, &name,
			TAG_INVALID) < 0) {
		return -ERR_PROTOCOL;
	}
	if (name == NULL)
		return -ERR_INVALID;
	std::map<uint32, PulseStream*>::iterator found
		= client->streams.find(channel);
	if (found == client->streams.end())
		return -ERR_NOENTITY;
	props_set(&found->second->Props(), "media.name", name);
	_ReplyAck(client, tag);
	_Broadcast(SUBSCRIPTION_EVENT_SINK_INPUT | SUBSCRIPTION_EVENT_CHANGE,
		found->second->Index());
	return 0;
}


/*!	SET_SINK_INPUT_VOLUME and _MUTE: the stream's own volume, applied in
	the sound player's callback, on top of the system mixer's
	per-application volume (which the user sets in Media preferences and
	which is remembered per application). Any client may set any stream's
	(pavucontrol does), as with PulseAudio.
*/
int
PulseServer::_SetSinkInputVolume(Client* client, uint32 command, uint32 tag,
	struct message* m)
{
	uint32 index;
	struct volume volume;
	bool mute = false;
	if (message_get(m, TAG_U32, &index, TAG_INVALID) < 0)
		return -ERR_PROTOCOL;
	if (command == COMMAND_SET_SINK_INPUT_VOLUME) {
		if (message_get(m, TAG_CVOLUME, &volume, TAG_INVALID) < 0)
			return -ERR_PROTOCOL;
	} else if (message_get(m, TAG_BOOLEAN, &mute, TAG_INVALID) < 0)
		return -ERR_PROTOCOL;

	PulseStream* stream = _FindStream(index, NULL);
	if (stream == NULL)
		return -ERR_NOENTITY;
	if (command == COMMAND_SET_SINK_INPUT_VOLUME)
		stream->SetVolume(volume);
	else
		stream->SetMuted(mute);
	_ReplyAck(client, tag);
	_Broadcast(SUBSCRIPTION_EVENT_SINK_INPUT | SUBSCRIPTION_EVENT_CHANGE,
		index);
	return 0;
}

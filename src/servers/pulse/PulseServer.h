/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef PULSE_SERVER_H
#define PULSE_SERVER_H


#include <atomic>
#include <deque>
#include <map>
#include <string>
#include <vector>

#include <OS.h>

#include "protocol/message.h"
#include "protocol/props.h"


class PulseStream;
struct sample_spec;


extern const char* const kPulseServerSignature;


/*!	The Pulse native protocol on a UNIX socket, for Linux programs under
	Renguin (roadmap R10 part 1; docs/design/linux-audio.md): playback into
	the Media Kit, one sink ("renga", the default output of the system
	mixer), no capture. One thread runs the event loop (poll() over the
	listening socket, the clients and a wake-up pipe); the sound players'
	callbacks only wake it.
*/
class PulseServer {
public:
								PulseServer();
								~PulseServer();

			status_t			Listen(const char* socketPath);
			void				SetSinkRate(uint32 rate);
			void				Run();
				// the event loop, until Quit()
			void				Quit();

			// any thread (the sound players' callbacks)
			void				Wake();

			// whether new connections are taken (the Renguin switch
			// "linux_audio"); checked at each connection
	typedef bool				(*EnabledHook)();
			void				SetEnabledHook(EnabledHook hook)
									{ fEnabled = hook; }

private:
			struct Client;

			void				_Accept();
			void				_CloseClient(Client* client);
			bool				_Read(Client* client);
			bool				_Flush(Client* client);
			bool				_HandlePacket(Client* client);
			bool				_HandleMemblock(Client* client);
			void				_StreamEvents();

			// replies
			struct message*		_NewReply(uint32 tag);
			struct message*		_NewCommand(uint32 command);
			void				_Queue(Client* client, struct message* message,
									uint32 channel = 0xffffffff);
			void				_ReplyAck(Client* client, uint32 tag);
			void				_ReplyError(Client* client, uint32 tag,
									uint32 error);
			void				_Broadcast(uint32 event, uint32 index);
			void				_SendRequest(Client* client,
									PulseStream* stream);

			// commands
			int					_DoCommand(Client* client, uint32 command,
									uint32 tag, struct message* m);
			int					_Auth(Client* client, uint32 tag,
									struct message* m);
			int					_SetClientName(Client* client, uint32 tag,
									struct message* m);
			int					_CreatePlaybackStream(Client* client,
									uint32 tag, struct message* m);
			int					_DeleteStream(Client* client, uint32 tag,
									struct message* m);
			int					_GetServerInfo(Client* client, uint32 tag);
			int					_GetInfo(Client* client, uint32 command,
									uint32 tag, struct message* m);
			int					_GetInfoList(Client* client, uint32 command,
									uint32 tag);
			int					_Lookup(Client* client, uint32 command,
									uint32 tag, struct message* m);
			int					_Subscribe(Client* client, uint32 tag,
									struct message* m);
			int					_StreamCommand(Client* client,
									uint32 command, uint32 tag,
									struct message* m);
			int					_GetPlaybackLatency(Client* client,
									uint32 tag, struct message* m);
			int					_SetBufferAttr(Client* client, uint32 tag,
									struct message* m);
			int					_UpdateProplist(Client* client,
									uint32 command, uint32 tag,
									struct message* m);
			int					_SetStreamName(Client* client, uint32 tag,
									struct message* m);
			int					_SetSinkInputVolume(Client* client,
									uint32 command, uint32 tag,
									struct message* m);

			void				_FillSink(Client* client, struct message* m);
			void				_FillClient(Client* client, struct message* m,
									Client* about);
			void				_FillSinkInput(Client* client,
									struct message* m, Client* owner,
									PulseStream* stream);
			PulseStream*		_FindStream(uint32 index, Client** _owner);
			std::string			_PlayerName(Client* client);

			int					fListenFD;
			int					fWakeUp[2];
			std::atomic<bool>	fQuit;
			std::atomic<bool>	fWakePending;
			std::vector<Client*> fClients;
			uint32				fNextClientIndex;
			uint32				fNextStreamIndex;
			uint32				fStreamCount;
			uint32				fSinkRate;
			uint32				fCookie;
			EnabledHook			fEnabled;
};


#endif	// PULSE_SERVER_H

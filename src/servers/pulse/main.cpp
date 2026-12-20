/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	pulse_server: sound for Linux programs under Renguin (roadmap R10 part
	1, relay M-21; docs/design/linux-audio.md). Speaks the PulseAudio
	native protocol on $XDG_RUNTIME_DIR/pulse/native
	(/boot/system/var/run/user/<uid>/pulse/native), the socket the "linux"
	command names in PULSE_SERVER, and plays each stream through the Media
	Kit, where the system mixer shows each Linux program as an application
	of its own. Playback only: recording is refused.

	Experimental, not yet tested (tests in batch 20).

	Started at login by data/launch/user_pulse_server unless the Renguin
	switch "linux_audio" is off (~/config/settings/Renguin/settings,
	"linux_audio false"; Renguin Manager, Settings). The switch is also
	read at every connection, so turning it off takes effect for the next
	program at once. A background application (no Deskbar entry).

	pulse_server --address prints the address; --socket <path> listens
	there instead (tests).
*/


#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <Application.h>
#include <FindDirectory.h>
#include <MediaRoster.h>
#include <OS.h>
#include <Path.h>
#include <RuntimeDirectory.h>
#include <driver_settings.h>

#include "PulseServer.h"


static char sDefaultSocket[B_PATH_NAME_LENGTH + 16];


/*!	The Renguin switch "linux_audio" (on unless "linux_audio false" or
	another false value is in ~/config/settings/Renguin/settings), the same
	file and key the Renguin Manager writes and the launch file checks.
*/
static bool
linux_audio_enabled()
{
	BPath path;
	if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) != B_OK
		|| path.Append("Renguin/settings") != B_OK) {
		return true;
	}
	void* handle = load_driver_settings(path.Path());
	if (handle == NULL)
		return true;
	bool enabled = get_driver_boolean_parameter(handle, "linux_audio", true,
		true);
	unload_driver_settings(handle);
	return enabled;
}


/*!	$XDG_RUNTIME_DIR/pulse, mode 0700, made by descriptor inside the
	checked runtime directory without following a link; one that is a
	link, someone else's, or open to others is refused (as the runtime
	directory itself, RuntimeDirectory.h).
*/
static status_t
make_pulse_directory(const char* runtime, char* reason, size_t reasonSize)
{
	int parent = open(runtime, O_RDONLY | O_DIRECTORY | O_NOFOLLOW
		| O_CLOEXEC);
	if (parent < 0) {
		snprintf(reason, reasonSize, "%.96s: %s", runtime, strerror(errno));
		return B_NOT_ALLOWED;
	}
	if (mkdirat(parent, "pulse", 0700) != 0 && errno != EEXIST) {
		snprintf(reason, reasonSize, "mkdir pulse: %s", strerror(errno));
		close(parent);
		return B_NOT_ALLOWED;
	}
	int fd = openat(parent, "pulse", O_RDONLY | O_DIRECTORY | O_NOFOLLOW
		| O_CLOEXEC);
	close(parent);
	if (fd < 0) {
		snprintf(reason, reasonSize, "pulse: a link, or not a directory");
		return B_NOT_ALLOWED;
	}
	status_t status = BPrivate::check_runtime_directory_fd(fd, reason,
		reasonSize);
	close(fd);
	return status;
}


/*!	The system mixer's rate, which the sink reports (clients that follow
	it are not resampled); 48 kHz when the Media Kit does not say.
*/
static uint32
mixer_rate()
{
	BMediaRoster* roster = BMediaRoster::Roster();
	if (roster == NULL)
		return 48000;
	media_node mixer;
	if (roster->GetAudioMixer(&mixer) != B_OK)
		return 48000;
	media_output output;
	int32 count = 0;
	uint32 rate = 48000;
	if (roster->GetConnectedOutputsFor(mixer, &output, 1, &count) == B_OK
		&& count == 1 && output.format.u.raw_audio.frame_rate >= 8000) {
		rate = (uint32)output.format.u.raw_audio.frame_rate;
	}
	roster->ReleaseNode(mixer);
	return rate;
}


class PulseApplication : public BApplication {
public:
	PulseApplication(const char* socketPath, bool defaultSocket)
		:
		BApplication(kPulseServerSignature),
		fSocketPath(socketPath),
		fDefaultSocket(defaultSocket),
		fThread(-1)
	{
	}

	virtual void ReadyToRun()
	{
		char runtime[B_PATH_NAME_LENGTH];
		char reason[128] = "";
		if (fDefaultSocket) {
			if (make_runtime_directory(runtime, sizeof(runtime), reason,
					sizeof(reason)) != B_OK
				|| make_pulse_directory(runtime, reason, sizeof(reason))
					!= B_OK) {
				fprintf(stderr, "pulse_server: refusing the runtime "
					"directory %s: %s\n", runtime, reason);
				debug_printf("pulse_server: refusing the runtime directory "
					"%s: %s\n", runtime, reason);
				_Idle();
				return;
			}
		}
		status_t status = fServer.Listen(fSocketPath);
		if (status != B_OK) {
			fprintf(stderr, "pulse_server: cannot listen on %s: %s\n",
				fSocketPath, strerror(status));
			debug_printf("pulse_server: cannot listen on %s: %s\n",
				fSocketPath, strerror(status));
			_Idle();
			return;
		}
		fServer.SetEnabledHook(&linux_audio_enabled);
		fServer.SetSinkRate(mixer_rate());
		fThread = spawn_thread(_Run, "pulse protocol", B_DISPLAY_PRIORITY,
			this);
		resume_thread(fThread);
		debug_printf("pulse_server: listening on %s (experimental, not yet "
			"tested)\n", fSocketPath);
	}

	virtual bool QuitRequested()
	{
		fServer.Quit();
		if (fThread >= 0) {
			status_t result;
			wait_for_thread(fThread, &result);
		}
		return true;
	}

private:
	void _Idle()
	{
		// Nothing listens, so Linux programs play nothing, at once
		// (libpulse: connection refused). The server stays running
		// rather than quitting: launch_daemon would only restart it.
	}

	static status_t _Run(void* data)
	{
		((PulseApplication*)data)->fServer.Run();
		return B_OK;
	}

	const char*		fSocketPath;
	bool			fDefaultSocket;
	PulseServer		fServer;
	thread_id		fThread;
};


int
main(int argc, char** argv)
{
	char runtime[B_PATH_NAME_LENGTH];
	get_runtime_directory(runtime, sizeof(runtime));
	snprintf(sDefaultSocket, sizeof(sDefaultSocket), "%s/pulse/native",
		runtime);
	const char* socketPath = sDefaultSocket;
	bool defaultSocket = true;
	if (argc == 2 && strcmp(argv[1], "--address") == 0) {
		printf("unix:%s\n", sDefaultSocket);
		return 0;
	}
	if (argc == 3 && strcmp(argv[1], "--socket") == 0) {
		socketPath = argv[2];
		defaultSocket = false;
	}

	PulseApplication app(socketPath, defaultSocket);
	app.Run();
	return 0;
}

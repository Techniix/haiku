/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Only Renga's pulse_server can give its streams a Linux program's
	identity (R10 part 1, PulseStreamIdentity.h; review note on #156).

	pulse_server names each stream's sound player "pulse:<binary>/<name>",
	and the system mixer then shows the stream as the application
	"application/x-vnd.Renga-linux-<binary>". The mixer used to check only
	the producer team's signature, which any program can declare. A child
	of this program declares pulse_server's signature and plays under such
	a name; the mixer's streams (AudioStreamControl, what the Audio and
	Media preferences show) must keep it as what it is:

	  pulse_identity.listed           the child's stream is there
	  pulse_identity.not_linux        it is not shown as a Linux program
	                                  (no application/x-vnd.Renga-linux-*
	                                  signature, not the name it chose)
	  pulse_identity.server_path      the mixer's test for the real server
	                                  (the executable is the servers
	                                  directory's pulse_server) holds for a
	                                  system server: the registrar's
	                                  executable, from its app_info, is
	                                  find_directory(B_SYSTEM_SERVERS_
	                                  DIRECTORY)/registrar
	  pulse_identity.gone             once the child has quit, its stream
	                                  leaves the mixer within 5 s and the
	                                  child's team is gone: nothing of it
	                                  stays to play into later tests (a
	                                  full renga-raw run failed media
	                                  latency and click checks after this
	                                  test, relay A-28 merge group 1)

	On the old mixer the stream was shown as the Linux program "impostor".
*/


#include <Application.h>
#include <FindDirectory.h>
#include <MediaRoster.h>
#include <Path.h>
#include <Roster.h>
#include <SoundPlayer.h>

#include <math.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>

#include <AudioStreamControl.h>
#include <PulseStreamIdentity.h>


#define SUITE "pulse_identity"

static const char* kStreamName = RENGA_PULSE_STREAM_PREFIX
	"impostor/Impostor";
static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[300];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


static void
play_buffer(void* cookie, void* buffer, size_t size,
	const media_raw_audio_format& format)
{
	// silence: only the stream's identity matters here
	memset(buffer, 0, size);
}


//!	The child: pulse_server's signature, a pulse_server stream name.
static int
run_impostor()
{
	BApplication app(RENGA_PULSE_SERVER_SIGNATURE);
	media_raw_audio_format format = media_raw_audio_format::wildcard;
	format.format = media_raw_audio_format::B_AUDIO_FLOAT;
	format.channel_count = 2;
	format.frame_rate = 48000;
	format.byte_order = B_MEDIA_HOST_ENDIAN;
	format.buffer_size = 1024 * 2 * sizeof(float);
	BSoundPlayer player(&format, kStreamName, play_buffer, NULL, NULL);
	if (player.InitCheck() != B_OK)
		return 1;
	player.Start();
	player.SetHasData(true);
	char line[64];
	while (fgets(line, sizeof(line), stdin) != NULL) {
		if (strncmp(line, "quit", 4) == 0)
			break;
	}
	player.Stop();
	return 0;
}


//!	The child's stream, by team; false if it is not (yet) there.
static bool
find_stream(team_id team, BString& signature, BString& name)
{
	BPrivate::AudioStreamControl control;
	if (control.Update() != B_OK)
		return false;
	for (int32 i = 0; i < control.CountStreams(); i++) {
		const BPrivate::AudioStream* stream = control.StreamAt(i);
		if (stream->team == team) {
			signature = stream->signature;
			name = stream->name;
			return true;
		}
	}
	return false;
}


static bool
wait_mixer()
{
	// the media services may still be starting (the runner starts them
	// right before the first media test)
	for (int i = 0; i < 360; i++) {
		status_t status;
		BMediaRoster* roster = BMediaRoster::Roster(&status);
		media_node node;
		if (roster != NULL && roster->GetAudioMixer(&node) == B_OK) {
			media_output output;
			int32 count = 0;
			bool connected = roster->GetConnectedOutputsFor(node, &output, 1,
				&count) == B_OK && count == 1;
			roster->ReleaseNode(node);
			if (connected)
				return true;
		}
		snooze(250000);
	}
	return false;
}


int
main(int argc, char** argv)
{
	if (argc >= 2 && strcmp(argv[1], "impostor") == 0)
		return run_impostor();

	BApplication app("application/x-vnd.Renga-pulse-identity-test");
	printf("CE-SUITE %s START\n", SUITE);
	if (!wait_mixer()) {
		report("mixer", false, "no system mixer after 90 s");
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}
	if (be_roster->IsRunning(RENGA_PULSE_SERVER_SIGNATURE)) {
		printf("CE-INFO %s: pulse_server is running too\n", SUITE);
		fflush(stdout);
	}

	int fds[2];
	if (pipe(fds) != 0) {
		report("listed", false, "pipe: %s", strerror(errno));
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}
	pid_t child = fork();
	if (child == 0) {
		dup2(fds[0], 0);
		close(fds[1]);
		execl(argv[0], argv[0], "impostor", (char*)NULL);
		_exit(127);
	}
	close(fds[0]);

	// a team's main thread has the team's id
	BString signature;
	BString name;
	bool found = false;
	bigtime_t start = system_time();
	while (!found && system_time() - start < 15000000) {
		found = find_stream(child, signature, name);
		if (!found)
			snooze(100000);
	}
	report("listed", found, "the child's stream %s after %.1f s",
		found ? "listed" : "not listed",
		(system_time() - start) / 1000000.0);

	if (found) {
		bool isLinux = strncasecmp(signature.String(),
			RENGA_LINUX_APP_SIGNATURE_PREFIX,
			strlen(RENGA_LINUX_APP_SIGNATURE_PREFIX)) == 0;
		report("not_linux", !isLinux && name != "Impostor"
				&& strcasecmp(signature.String(),
					RENGA_PULSE_SERVER_SIGNATURE) == 0,
			"shown as \"%s\" (%s); want its own signature %s, not a "
			"Linux program's", name.String(), signature.String(),
			RENGA_PULSE_SERVER_SIGNATURE);
	} else
		report("not_linux", false, "no stream to look at");

	// the same comparison as AudioMixer's is_pulse_server(), on a server
	// that always runs
	app_info registrar;
	BPath executable;
	BPath servers;
	bool samePath = be_roster->GetAppInfo("application/x-vnd.haiku-registrar",
			&registrar) == B_OK
		&& executable.SetTo(&registrar.ref) == B_OK
		&& find_directory(B_SYSTEM_SERVERS_DIRECTORY, &servers) == B_OK
		&& servers.Append("registrar") == B_OK
		&& strcmp(executable.Path(), servers.Path()) == 0;
	report("server_path", samePath, "registrar runs %s; the servers "
		"directory's is %s", executable.Path() != NULL ? executable.Path()
			: "(unknown)", servers.Path() != NULL ? servers.Path()
			: "(unknown)");

	write(fds[1], "quit\n", 5);
	close(fds[1]);
	int status = 0;
	pid_t waited = waitpid(child, &status, 0);

	// the child's stream must go with it
	BString goneSignature;
	BString goneName;
	bool lingering = true;
	start = system_time();
	while (system_time() - start < 5000000) {
		lingering = find_stream(child, goneSignature, goneName);
		if (!lingering)
			break;
		snooze(100000);
	}
	team_info teamInfo;
	bool teamGone = get_team_info(child, &teamInfo) != B_OK;
	report("gone", waited == child && WIFEXITED(status)
			&& WEXITSTATUS(status) == 0 && !lingering && teamGone,
		"child exit %d, stream %s after %.1f s, team %s",
		WIFEXITED(status) ? WEXITSTATUS(status) : -1,
		lingering ? "still listed" : "gone",
		(system_time() - start) / 1000000.0, teamGone ? "gone" : "still there");

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

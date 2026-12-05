/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Renguin Manager (batch 5).

	  renguin_manager.status        --status: the layer is there, the Linux
	                                root (the harness's), its Alpine release
	                                and how many packages it has
	  renguin_manager.window        the window opens with its controls
	  renguin_manager.control_panel the Control Panel's Renguin page is the
	                                same view (its "Open the Linux shell"
	                                button is there)
	  renguin_manager.screenshots   the window
	  renguin_manager.display_scale (batch 12) the display scale for Linux
	                                programs: the Settings tab's menu and the
	                                Programs tab's are there; --display-scale
	                                sets the file the compositor reads (scale
	                                and a program's own) and removes it at
	                                100% with no program scale left
	  renguin_manager.flatpak_switch (batch 14) the Flatpak switch is off by
	                                default and on after "flatpak true"
	  renguin_manager.flatpak_sandbox_switch (R5 PR B) "flatpak_sandbox" is
	                                on by default; "--flatpak sandbox" says
	                                enforced with "flatpak" on as well
	  renguin_manager.flatpak_tab   (R5 PR B) the window's Flatpak tab: the
	                                search, results, installed list,
	                                permissions and Add Flathub controls
	  renguin_manager.flatpak_backend (R5 PR B) the tab's operations through
	                                "--flatpak": the layer's test app
	                                installed from its local repository,
	                                listed, its permissions with "enforced
	                                yes", removed and gone from the list
	  renguin_manager.flatpak_flathub (R5 PR B) "--flatpak add-flathub" with
	                                the layer's pinned flathub.flatpakrepo
	                                (no network): the remote is there with
	                                Flathub's URL; a second time does no harm
*/


#include <Application.h>
#include <Messenger.h>
#include <OS.h>
#include <Roster.h>
#include <String.h>

#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>


#define SUITE "renguin_manager"

static const char* kApp = "/boot/system/apps/RenguinManager";
static const char* kSignature = "application/x-vnd.Renga-RenguinManager";
static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[500];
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


static BString
run(const char* command, int* _status = NULL)
{
	BString output;
	FILE* pipe = popen(command, "r");
	if (pipe == NULL)
		return output;
	char buffer[1024];
	size_t bytes;
	while ((bytes = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
		output.Append(buffer, bytes);
	int status = pclose(pipe);
	if (_status != NULL)
		*_status = status;
	return output;
}


static bool
has_view(BMessenger& app, const char* view)
{
	BMessage request(B_GET_PROPERTY);
	request.AddSpecifier("Frame");
	request.AddSpecifier("View", view);
	request.AddSpecifier("Window", (int32)0);
	BMessage reply;
	BRect frame;
	return app.SendMessage(&request, &reply, 2000000, 2000000) == B_OK
		&& reply.FindRect("result", &frame) == B_OK;
}


/*!	R5 PR B: the Flatpak tab's operations through "--flatpak", with the
	harness's Flatpak layer (its local repository and Flathub's pinned
	.flatpakrepo). The user installation is the default one
	(~/.local/share/flatpak in the Linux root's view of the home); it is
	removed afterwards if the test made it.
*/
static void
run_flatpak_checks()
{
	const char* kManager = "/boot/system/apps/RenguinManager --flatpak";
	const char* kRoot = "/boot/system/non-packaged/compat/linux";

	// the permissions marked "not confined" (the security model's native
	// helpers): Renga's servers reached, a right taken away ("!x11") not
	// marked, and nothing for an app with none of them
	BString marked = run(BString("printf '[Context]\\nshared=ipc;\\n"
		"sockets=wayland;!x11;pulseaudio;\\ndevices=all;\\n\\n"
		"[Session Bus Policy]\\norg.freedesktop.Notifications=talk\\n' | ")
		<< kManager << " not-confined 2>&1", NULL);
	BString none = run(BString("printf '[Context]\\nshared=ipc;\\n"
		"filesystems=home;\\n' | ") << kManager << " not-confined 2>&1",
		NULL);
	BString markedShown(marked);
	markedShown.ReplaceAll("\n", "; ");
	report("flatpak_not_confined",
		marked == "not-confined\twayland\nnot-confined\tpulseaudio\n"
			"not-confined\tdevices\nnot-confined\tsession-bus-names\n"
			&& none.IsEmpty(),
		"marked [%s], with none of them [%s]", markedShown.String(),
		none.String());

	BString repo = BString(kRoot) << "/opt/renguin-data/flatpak/repo/summary";
	if (access((BString(kRoot) << "/usr/bin/flatpak").String(), X_OK) != 0
		|| access(repo.String(), F_OK) != 0) {
		printf("CE-INFO no Flatpak layer: flatpak_backend and "
			"flatpak_flathub not checked\n");
		return;
	}
	bool hadUserDir = access("/boot/home/.local/share/flatpak", F_OK) == 0;
	const char* kLinux = "cd /tmp && /bin/linux /bin/sh -c '"
		"mkdir -p \"$XDG_RUNTIME_DIR\"; ";

	// the layer's local repository as a remote (as the harness's other
	// Flatpak checks add it), with a small free-space floor
	run(BString(kLinux) << "flatpak --user remote-add --if-not-exists "
		"--no-gpg-verify renga-test /opt/renguin-data/flatpak/repo && "
		"ostree --repo=$HOME/.local/share/flatpak/repo config set "
		"core.min-free-space-size 16MB' 2>&1", NULL);
	int installStatus = -1;
	BString install = run(BString(kManager) << " install renga-test "
		"org.renga.Hello 2>&1", &installStatus);
	BString listed = run(BString(kManager) << " list 2>&1", NULL);
	BString permissions = run(BString(kManager)
		<< " permissions org.renga.Hello 2>&1", NULL);
	int removeStatus = -1;
	BString removed = run(BString(kManager) << " remove org.renga.Hello 2>&1",
		&removeStatus);
	BString after = run(BString(kManager) << " list 2>&1", NULL);
	BString shown(permissions);
	shown.ReplaceAll("\n", "; ");
	report("flatpak_backend", installStatus == 0
			&& listed.FindFirst("org.renga.Hello\t") >= 0
			&& permissions.FindFirst("enforced\tyes") >= 0
			&& permissions.FindFirst("shared=ipc;") >= 0
			&& permissions.FindFirst("not-confined") < 0
			&& removeStatus == 0
			&& after.FindFirst("org.renga.Hello\t") < 0,
		"install %d, listed %s, permissions [%s], remove %d, after %s",
		installStatus, listed.FindFirst("org.renga.Hello\t") >= 0
			? "yes" : "no", shown.String(), removeStatus,
		after.FindFirst("org.renga.Hello\t") >= 0 ? "still listed"
			: "gone");

	// Flathub from the pinned file (no network needed to add it)
	int first = -1, second = -1;
	BString added = run(BString(kManager) << " add-flathub /opt/renguin-data/"
		"flatpak/flathub.flatpakrepo 2>&1", &first);
	added.ReplaceAll("\n", "; ");
	run(BString(kManager) << " add-flathub /opt/renguin-data/flatpak/"
		"flathub.flatpakrepo 2>&1", &second);
	BString remotes = run(BString(kLinux) << "flatpak --user remotes "
		"--columns=name,url' 2>&1", NULL);
	BString remotesShown(remotes);
	remotesShown.ReplaceAll("\n", "; ");
	// Flathub's signing key imported (gpg through gpgme: R5 PR B)
	BString keys = run(BString(kLinux) << "ostree --repo=$HOME/.local/share/"
		"flatpak/repo remote gpg-list-keys flathub' 2>&1", NULL);
	bool keyed = keys.FindFirst("flathub@flathub.org") >= 0;
	report("flatpak_flathub", first == 0 && second == 0
			&& remotes.FindFirst("flathub") >= 0
			&& remotes.FindFirst("https://dl.flathub.org/repo/") >= 0
			&& keyed,
		"add %d [%s], again %d; remotes: %s; signing key %s", first,
		added.String(), second, remotesShown.String(),
		keyed ? "imported" : "missing");

	// what the test made goes
	run(BString(kLinux) << "flatpak --user uninstall --all -y; "
		"flatpak --user remote-delete --force flathub; "
		"flatpak --user remote-delete --force renga-test' >/dev/null 2>&1",
		NULL);
	if (!hadUserDir)
		run("rm -rf /boot/home/.local/share/flatpak", NULL);
}


static BMessenger
launch(const char* signature, team_id* _team)
{
	be_roster->Launch(signature, (BMessage*)NULL, _team);
	BMessenger messenger;
	for (int i = 0; i < 100 && !messenger.IsValid(); i++) {
		snooze(100000);
		messenger = BMessenger(signature);
	}
	snooze(2000000);
	return messenger;
}


int
main()
{
	BApplication app("application/x-vnd.Renga-renguin-manager-test");
	printf("CE-SUITE %s START\n", SUITE);
	if (access(kApp, X_OK) != 0) {
		printf("CE-INFO no %s on this image, nothing to test\n", kApp);
		printf("CE-SUITE %s DONE failures=0\n", SUITE);
		return 0;
	}

	int status;
	BString output = run("/boot/system/apps/RenguinManager --status "
		"2>/dev/null", &status);
	bool rootThere = access("/boot/system/non-packaged/compat/linux/bin/sh",
		F_OK) == 0;
	BString shown(output);
	shown.ReplaceAll("\n", "; ");
	report("status", status == 0
			&& output.FindFirst("layer\tLinux programs: available") >= 0
			&& (!rootThere || (output.FindFirst("release\tLinux system: "
					"Alpine Linux ") >= 0
				&& output.FindFirst("packages\tLinux packages installed: 0")
					< 0)),
		"%s", shown.String());

	// batch 10: the switches, on by default, read back from the settings
	// files (a kernel one and a user one)
	report("switches", output.FindFirst("switch\tvdso\ton") >= 0
			&& output.FindFirst("switch\txattrs\ton") >= 0
			&& output.FindFirst("switch\tbadge\ton") >= 0
			&& output.FindFirst("switch\topen_with\ton") >= 0
			&& output.FindFirst("switch\tappimage\ton") >= 0
			&& output.FindFirst("switch\ttheme\ton") >= 0
			&& output.FindFirst("switch\tapk_sync\ton") >= 0
			&& output.FindFirst("switch\tserver_frames\ton") >= 0
			&& output.FindFirst("switch\tdeskbar_entries\ton") >= 0,
		"%s", shown.String());
	BString kernelSettings = run("cat ~/config/settings/kernel/drivers/renguin "
		"2>/dev/null", NULL);
	BString userSettings = run("cat ~/config/settings/Renguin/settings "
		"2>/dev/null", NULL);
	run("mkdir -p ~/config/settings/kernel/drivers ~/config/settings/Renguin "
		"&& echo 'vdso false' > ~/config/settings/kernel/drivers/renguin "
		"&& printf 'badge false\\nflatpak true\\n"
			"chromium_no_sandbox true\\n' "
			"> ~/config/settings/Renguin/settings", NULL);
	BString changed = run("/boot/system/apps/RenguinManager --status "
		"2>/dev/null", NULL);
	report("switches_read", changed.FindFirst("switch\tvdso\toff") >= 0
			&& changed.FindFirst("switch\tbadge\toff") >= 0
			&& changed.FindFirst("switch\txattrs\ton") >= 0,
		"after writing vdso false and badge false");
	// batch 14: the Flatpak switch (step 1, no sandbox) is the one switch
	// off by default: off while the settings do not name it (the status
	// above, read before this test wrote any), on once "flatpak true" is
	// written
	report("flatpak_switch", (userSettings.FindFirst("flatpak") >= 0
				|| output.FindFirst("switch\tflatpak\toff") >= 0)
			&& changed.FindFirst("switch\tflatpak\ton") >= 0,
		"default %s, after \"flatpak true\": %s",
		output.FindFirst("switch\tflatpak\toff") >= 0 ? "off"
			: output.FindFirst("switch\tflatpak\ton") >= 0 ? "on" : "missing",
		changed.FindFirst("switch\tflatpak\ton") >= 0 ? "on" : "not on");

	// R5 PR B: the sandbox switch, on by default
	report("flatpak_sandbox_switch",
		output.FindFirst("switch\tflatpak_sandbox\ton") >= 0
			&& run("/boot/system/apps/RenguinManager --flatpak sandbox", NULL)
				.FindFirst("sandbox\tenforced") >= 0,
		"default %s; with \"flatpak true\": %s",
		output.FindFirst("switch\tflatpak_sandbox\ton") >= 0 ? "on" : "not on",
		run("/boot/system/apps/RenguinManager --flatpak sandbox", NULL)
			.Trim().String());
	run_flatpak_checks();

	// batch 17 (R6): Linux Chromium's sandbox is on by default and said so;
	// the switch "chromium_no_sandbox" (off by default) turns it off, and
	// the status says that plainly
	// review of PR #109, finding 6: without a GPU render node (QEMU) the
	// launcher runs the GPU process without its sandbox, and the line says so
	bool renderNode = access("/dev/dri/renderD128", F_OK) == 0;
	bool gpuSaid = renderNode
		|| output.FindFirst("GPU process unsandboxed") >= 0;
	report("chromium_sandbox", (userSettings.FindFirst("chromium_no_sandbox")
				>= 0 || (output.FindFirst("switch\tchromium_no_sandbox\toff")
					>= 0 && output.FindFirst("chromiumSandbox\tLinux "
						"Chromium's sandbox: on") >= 0 && gpuSaid))
			&& changed.FindFirst("switch\tchromium_no_sandbox\ton") >= 0
			&& changed.FindFirst("chromiumSandbox\tLinux Chromium's sandbox: "
				"off") >= 0,
		"default: switch %s, [%s], GPU process said %d (render node %d); "
		"after \"chromium_no_sandbox true\": %s",
		output.FindFirst("switch\tchromium_no_sandbox\toff") >= 0 ? "off"
			: output.FindFirst("switch\tchromium_no_sandbox\ton") >= 0 ? "on"
			: "missing",
		output.FindFirst("chromiumSandbox\tLinux Chromium's sandbox: on")
			>= 0 ? "says on" : "does not say on", gpuSaid, renderNode,
		changed.FindFirst("chromiumSandbox\tLinux Chromium's sandbox: off")
			>= 0 ? "says off" : "does not say off");
	if (kernelSettings.IsEmpty())
		run("rm -f ~/config/settings/kernel/drivers/renguin", NULL);
	if (userSettings.IsEmpty())
		run("rm -f ~/config/settings/Renguin/settings", NULL);

	team_id team = -1;
	BMessenger messenger = launch(kSignature, &team);
	report("window", messenger.IsValid() && has_view(messenger, "openShell")
			&& has_view(messenger, "renguinTabs"),
		"team %" B_PRId32, team);
	// R5 PR B: the Flatpak tab's controls
	{
		const char* const kFlatpakViews[] = { "flatpakSandbox",
			"flatpakSearch", "flatpakSearchButton", "flatpakResults",
			"flatpakInstall", "flatpakInstalled", "flatpakRemove",
			"flatpakPermissions", "flatpakAddFlathub",
			"switch_flatpak_sandbox", NULL };
		BString missing;
		for (int i = 0; kFlatpakViews[i] != NULL; i++) {
			if (!has_view(messenger, kFlatpakViews[i]))
				missing << " " << kFlatpakViews[i];
		}
		report("flatpak_tab", missing.IsEmpty(), "%s",
			missing.IsEmpty() ? "all there" : missing.String());
	}
	{
		bool menus = has_view(messenger, "displayScale")
			&& has_view(messenger, "programScale");
		const char* file = "~/config/settings/Renga/renguin_display_scale";
		run("/boot/system/apps/RenguinManager --display-scale 1.5", NULL);
		BString set = run(BString("cat ") << file << " 2>/dev/null", NULL);
		BString printed = run("/boot/system/apps/RenguinManager "
			"--display-scale", NULL);
		run("/boot/system/apps/RenguinManager --display-scale 2 foot", NULL);
		BString program = run(BString("cat ") << file << " 2>/dev/null",
			NULL);
		run("/boot/system/apps/RenguinManager --display-scale 0 foot", NULL);
		run("/boot/system/apps/RenguinManager --display-scale 1", NULL);
		int status = 0;
		run(BString("test -e ") << file, &status);
		report("display_scale", menus && set.FindFirst("scale 1.500") >= 0
				&& printed.FindFirst("scale\t1.500") >= 0
				&& program.FindFirst("program foot 2.000") >= 0
				&& status != 0,
			"menus %d, set: %s, printed: %s, program line %d, removed at "
			"100%% %d", menus, set.FindFirst("scale 1.500") >= 0 ? "yes" : "no",
			printed.Trim().String(),
			program.FindFirst("program foot 2.000") >= 0, status != 0);
	}
	printf("CE-HOST screenshot renguin_manager\n");
	fflush(stdout);
	snooze(1500000);
	messenger.SendMessage(B_QUIT_REQUESTED);
	snooze(500000);
	if (team >= 0)
		kill(team, SIGKILL);

	if (access("/boot/system/apps/ControlPanel", X_OK) == 0) {
		team_id panel = -1;
		BMessenger controlPanel = launch(
			"application/x-vnd.Renga-ControlPanel", &panel);
		BMessage request('cpPg');
		request.AddString("id", "renguin");
		BMessage reply;
		controlPanel.SendMessage(&request, &reply, 5000000, 5000000);
		snooze(500000);
		report("control_panel", BString(reply.GetString("page", ""))
				== "renguin" && has_view(controlPanel, "openShell"),
			"page \"%s\"", reply.GetString("page", ""));
		controlPanel.SendMessage(B_QUIT_REQUESTED);
		snooze(500000);
		if (panel >= 0)
			kill(panel, SIGKILL);
	}

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

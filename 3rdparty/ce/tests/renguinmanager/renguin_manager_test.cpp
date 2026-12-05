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
	                                previewed (its permissions, none
	                                marked), installed from its local
	                                repository,
	                                listed, its permissions with "enforced
	                                yes", removed and gone from the list
	  renguin_manager.flatpak_flathub (R5 PR B) "--flatpak add-flathub"
	                                with the image's pinned
	                                flathub.flatpakrepo (no network): the
	                                remote is there with Flathub's URL and
	                                signing key; a second time, with the
	                                key removed, imports it again
	  renguin_manager.flatpak_not_confined (R5 PR B) the permissions marked
	                                "not confined" (Renga's servers and
	                                settings, the host's loopback)
	  renguin_manager.flatpak_sandbox_status (R5 PR B) the Settings tab says
	                                whether Flatpak's sandbox is on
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


/*!	The "not-confined" lines of \a output, each as its mark's first two
	fields ("<reason>\t<grant>" for a file system grant, the code alone
	for the others), one per line
*/
static BString
first_fields(const BString& output)
{
	BString result;
	int32 start = 0;
	while (start < output.Length()) {
		int32 end = output.FindFirst('\n', start);
		if (end < 0)
			end = output.Length();
		BString line;
		output.CopyInto(line, start, end - start);
		start = end + 1;
		if (!line.StartsWith("not-confined\t"))
			continue;
		line.Remove(0, 13);
		int32 tab = line.FindFirst('\t');
		if (tab >= 0) {
			int32 second = line.FindFirst('\t', tab + 1);
			if (second >= 0)
				line.Truncate(second);
		}
		result << line << "\n";
	}
	return result;
}


//! The mark (without "not-confined\t") of the grant \a grant in \a output
static BString
mark_line(const BString& output, const char* grant)
{
	BString wanted("\t");
	wanted << grant << "\t";
	int32 start = 0;
	while (start < output.Length()) {
		int32 end = output.FindFirst('\n', start);
		if (end < 0)
			end = output.Length();
		BString line;
		output.CopyInto(line, start, end - start);
		start = end + 1;
		if (line.StartsWith("not-confined\t") && line.FindFirst(wanted) > 0) {
			line.Remove(0, 13);
			return line;
		}
	}
	return BString();
}


//! The value of the --status line \a name in \a output
static BString
status_line(const BString& output, const char* name)
{
	BString key(name);
	key << "\t";
	int32 start = output.FindFirst(key);
	if (start < 0)
		return BString("(none)");
	start += key.Length();
	int32 end = output.FindFirst('\n', start);
	BString value;
	output.CopyInto(value, start, (end < 0 ? output.Length() : end) - start);
	return value;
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

	// the permissions marked "not confined": review of PR #116. Round 3:
	// a file system grant is confined only inside the safe folders
	// (xdg-download, -documents, -music, -pictures, -videos, -desktop,
	// -templates, -public-share, their subfolders) or the application's own
	// ~/.var/app/<id>, after its links are followed; every other one is
	// marked, with a reason (fails closed). A grant's mark is
	// "<reason>\t<grant>\t<where it leads>\t<rw|ro>"; the first two fields
	// are compared (where it leads depends on the image's links). A right
	// taken away ("!x11", "!home") is not marked.
	BString markedRaw = run(BString("printf '[Context]\\n"
		"shared=network;ipc;\\nsockets=wayland;!x11;pulseaudio;\\n"
		"devices=all;input;\\nfilesystems=home;!host;/tmp;"
		"xdg-run/pipewire-0;~/config/settings:ro;/boot/home/x;"
		"host-etc;\\n\\n[Session Bus Policy]\\n"
		"org.freedesktop.Notifications=talk\\n"
		"org.freedesktop.Flatpak=talk\\n' | ")
		<< kManager << " not-confined 2>&1", NULL);
	BString marked = first_fields(markedRaw);
	BString none = run(BString("printf '[Context]\\n"
		"filesystems=!home;!xdg-config;\\nfeatures=multiarch;"
		"per-app-dev-shm;\\npersistent=.renga\\n\\n[Environment]\\n"
		"RENGA=1\\n' | ") << kManager << " not-confined 2>&1", NULL);
	BString home = first_fields(run(BString("printf '[Context]\\n"
		"filesystems=home;\\n' | ") << kManager << " not-confined 2>&1",
		NULL));
	// round 2: links followed (/var/tmp to the shared /tmp), the cache,
	// the settings of unsandboxed Linux programs
	BString moreRaw = run(BString("printf '[Context]\\nfilesystems=/var/tmp;"
		"/var;xdg-cache;~/.cache/x;xdg-config/git;~/.config;~/.bashrc;"
		"~/.profile:ro;/boot/home/.zshrc;\\n' | ") << kManager
		<< " not-confined 2>&1", NULL);
	BString more = first_fields(moreRaw);
	// round 3 (E, F): Haiku's /system and /packages (Renguin's tree falls
	// through to them), host-root, an unknown grant, xdg-data, /run, the
	// Linux system's files
	BString other = first_fields(run(BString("printf '[Context]\\n"
		"filesystems=/system;/packages/x;host-root;renga-unknown;xdg-data;"
		"/run;/usr/share/fonts;\\n' | ") << kManager << " not-confined 2>&1",
		NULL));
	// the safe folders: unmarked; nested under another writable grant, or
	// not there yet ("can change": a link can take its place first); out
	// of them through ".."; the application's own ~/.var/app/<id> (made
	// here if missing, removed after)
	bool madeMusic = access("/boot/home/Music", F_OK) != 0;
	bool madeVar = access("/boot/home/.var/app/org.renga.Hello", F_OK) != 0;
	run("mkdir -p /boot/home/Music /boot/home/.var/app/org.renga.Hello",
		NULL);
	BString safe = first_fields(run(BString("printf '[Context]\\n"
		"filesystems=xdg-music;xdg-music/sub:ro;"
		"xdg-videos/renga-none;~/.var/app/org.renga.Hello;"
		"~/.var/app/org.other.App;\\n' | ") << kManager
		<< " not-confined org.renga.Hello 2>&1", NULL));
	// out of a safe folder through "..": the home (and xdg-music, under
	// that writable grant, can change)
	BString escape = first_fields(run(BString("printf '[Context]\\n"
		"filesystems=xdg-music;xdg-music/..;\\n' | ") << kManager
		<< " not-confined 2>&1", NULL));
	if (madeMusic)
		run("rmdir /boot/home/Music", NULL);
	if (madeVar) {
		run("rmdir /boot/home/.var/app/org.renga.Hello "
			"/boot/home/.var/app /boot/home/.var 2>/dev/null", NULL);
	}
	// review of PR #121 (B): a folder above the runtime directory
	// (/boot/system/var/run/user/<uid>) holds the real bus and Wayland too
	BString ancestors = first_fields(run(BString("printf '[Context]\\n"
		"filesystems=/boot;/boot/system/var;/boot/system/var/run/user;"
		"\\n' | ") << kManager << " not-confined 2>&1", NULL));
	// round 4 (5): the other keys fail closed too: every socket the
	// sandbox does not confine on Renga, every device (dri as well: no
	// render node reviewed yet), the features that open the host, shared
	// ipc, and keys and sections the Manager does not know
	BString rights = first_fields(run(BString("printf '[Context]\\n"
		"sockets=ssh-auth;gpg-agent;cups;pcsc;inherit-wayland-socket;"
		"renga-sock;\\ndevices=dri;kvm;shm;usb;renga-dev;\\n"
		"features=devel;bluetooth;canbus;multiarch;per-app-dev-shm;"
		"renga-feat;\\nrenga-key=1\\n\\n[USB Devices]\\n"
		"enumerable-devices=all\\n' | ") << kManager
		<< " not-confined 2>&1", NULL));
	// round 4 (1-4): the folders as Flatpak finds them, in
	// ~/.config/user-dirs.dirs (made here, an existing one kept aside):
	// Music a link into ~/.config, Videos the home itself, Documents in
	// ~/.local, a link loop in Pictures (fails closed: "other"); a folder
	// in the application's own ~/.var/app/<id> "can change"; Pictures, a
	// real folder, confined
	run("mkdir -p /boot/home/.config /boot/home/renga-pics && "
		"[ ! -e /boot/home/.config/user-dirs.dirs ] || mv "
		"/boot/home/.config/user-dirs.dirs "
		"/boot/home/.config/user-dirs.dirs.renga-kept; "
		"ln -sfn /boot/home/.config /boot/home/renga-link-music; "
		"ln -sfn loop /boot/home/renga-pics/loop; printf "
		"'XDG_MUSIC_DIR=\"$HOME/renga-link-music\"\\n"
		"XDG_VIDEOS_DIR=\"$HOME\"\\n"
		"XDG_PICTURES_DIR=\"$HOME/renga-pics\"\\n"
		"XDG_DOCUMENTS_DIR=\"/boot/home/.local/renga-docs\"\\n' "
		"> /boot/home/.config/user-dirs.dirs", NULL);
	madeVar = access("/boot/home/.var/app/org.renga.Hello", F_OK) != 0;
	run("mkdir -p /boot/home/.var/app/org.renga.Hello", NULL);
	BString folders = first_fields(run(BString("printf '[Context]\\n"
		"filesystems=xdg-music;xdg-videos;xdg-documents;xdg-pictures/loop;"
		"~/.var/app/org.renga.Hello/x;\\n' | ") << kManager
		<< " not-confined org.renga.Hello 2>&1", NULL));
	BString pictures = run(BString("printf '[Context]\\n"
		"filesystems=xdg-pictures;\\n' | ") << kManager
		<< " not-confined org.renga.Hello 2>&1", NULL);
	run("rm -f /boot/home/.config/user-dirs.dirs "
		"/boot/home/renga-link-music; rm -rf /boot/home/renga-pics; "
		"[ ! -e /boot/home/.config/user-dirs.dirs.renga-kept ] || mv "
		"/boot/home/.config/user-dirs.dirs.renga-kept "
		"/boot/home/.config/user-dirs.dirs", NULL);
	if (madeVar) {
		run("rmdir /boot/home/.var/app/org.renga.Hello "
			"/boot/home/.var/app /boot/home/.var 2>/dev/null", NULL);
	}
	bool keysOK = rights == "ssh-auth\ngpg-agent\ncups\npcsc\nwayland\n"
		"other\tsockets=renga-sock\ndevices-dri\ndevices-kvm\n"
		"devices-shm\ndevices-usb\nother\tdevices=renga-dev\n"
		"feature-devel\nfeature-bluetooth\nfeature-canbus\n"
		"other\tfeatures=renga-feat\nother\trenga-key\n"
		"other\t[USB Devices]\n";
	bool foldersOK = folders == "linux-settings\txdg-music\n"
		"home\txdg-videos\ndata\txdg-documents\nother\txdg-pictures/loop\n"
		"may-change\t~/.var/app/org.renga.Hello/x\n"
		&& pictures.IsEmpty();
	// G: the mark says where the grant leads, not only how it is written:
	// the Linux /tmp is Haiku's (the root has none), a link to
	// /boot/system/cache/tmp
	BString varTmpLine = mark_line(markedRaw, "/tmp");
	bool labelled = !varTmpLine.IsEmpty()
		&& varTmpLine.FindFirst("tmp\t/tmp\t/tmp\t") < 0
		&& varTmpLine.FindFirst("tmp\t/tmp\t") == 0;
	bool markedOK = marked == "network\nipc\nwayland\npulseaudio\ndevices\n"
		"devices-input\nhome\thome\ntmp\t/tmp\nxdg-run\txdg-run/pipewire-0\n"
		"home-config\t~/config/settings\nhome\t/boot/home/x\n"
		"host-etc\thost-etc\nsession-bus-names\nflatpak-spawn\n";
	bool moreOK = more == "tmp\t/var/tmp\nvar\t/var\ncache\txdg-cache\n"
		"cache\t~/.cache/x\nlinux-settings\txdg-config/git\n"
		"linux-settings\t~/.config\nlinux-settings\t~/.bashrc\n"
		"linux-settings\t~/.profile\nlinux-settings\t/boot/home/.zshrc\n";
	// (/system is Haiku's /boot/system, above the runtime directory: PR
	// #121 (B) marks it like xdg-run)
	bool otherOK = other == "xdg-run\t/system\nsystem\t/packages/x\n"
		"host-root\thost-root\nother\trenga-unknown\ndata\txdg-data\n"
		"run\t/run\nlinux-system\t/usr/share/fonts\n";
	bool safeOK = safe == "may-change\txdg-music/sub\n"
		"may-change\txdg-videos/renga-none\n"
		"home\t~/.var/app/org.other.App\n";
	bool escapeOK = escape == "may-change\txdg-music\nhome\txdg-music/..\n";
	// (which parts failed first: the detail is cut at 600 characters)
	bool ancestorsOK = ancestors == "xdg-run\t/boot\n"
		"xdg-run\t/boot/system/var\nxdg-run\t/boot/system/var/run/user\n";
	report("flatpak_not_confined", ancestorsOK && markedOK && none.IsEmpty()
			&& home == "home\thome\n" && moreOK && otherOK && safeOK
			&& escapeOK && labelled && keysOK && foldersOK,
		"ok: ancestors %d [%s] marked %d none %d home %d more %d other %d safe %d escape %d "
		"label %d keys %d folders %d; keys [%s], folders [%s] [%s], "
		"other [%s], safe [%s], escape [%s], /tmp [%s], marked [%s], "
		"more [%s]", ancestorsOK,
		BString(ancestors).ReplaceAll("\n", "; ").String(), markedOK,
		none.IsEmpty(), home == "home\thome\n",
		moreOK, otherOK, safeOK, escapeOK, labelled, keysOK, foldersOK,
		BString(rights).ReplaceAll("\n", "; ").String(),
		BString(folders).ReplaceAll("\n", "; ").String(),
		BString(pictures).ReplaceAll("\n", "; ").String(),
		BString(other).ReplaceAll("\n", "; ").String(),
		BString(safe).ReplaceAll("\n", "; ").String(),
		BString(escape).ReplaceAll("\n", "; ").String(),
		BString(varTmpLine).ReplaceAll("\t", " | ").String(),
		BString(marked).ReplaceAll("\n", "; ").String(),
		BString(more).ReplaceAll("\n", "; ").String());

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
	// review of PR #116, finding 3: the permissions before the install
	int previewStatus = -1;
	BString preview = run(BString(kManager) << " preview renga-test "
		"org.renga.Hello 2>&1", &previewStatus);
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
	// (round 4: shared=ipc, the host's System V IPC, is marked)
	report("flatpak_backend", previewStatus == 0
			&& preview.FindFirst("shared=ipc;") >= 0
			&& first_fields(preview) == "ipc\n"
			&& installStatus == 0
			&& listed.FindFirst("org.renga.Hello\t") >= 0
			&& permissions.FindFirst("enforced\tyes") >= 0
			&& permissions.FindFirst("shared=ipc;") >= 0
			&& first_fields(permissions) == "ipc\n"
			&& removeStatus == 0
			&& after.FindFirst("org.renga.Hello\t") < 0,
		"preview %d [%s], install %d, listed %s, permissions [%s], remove %d, "
		"after %s", previewStatus, preview.Trim().String(), installStatus,
		listed.FindFirst("org.renga.Hello\t") >= 0 ? "yes" : "no",
		shown.String(), removeStatus,
		after.FindFirst("org.renga.Hello\t") >= 0 ? "still listed"
			: "gone");

	// Flathub from the file the image ships (review of PR #116, finding 8:
	// preferred to the download; no network needed to add it), and a
	// second time with the key gone: the key is imported again
	// review of PR #116, round 2 (finding B): nothing is written where a
	// program with xdg-cache could swap it; a link planted there is not
	// followed
	const char* kPlanted = "/boot/home/renga-flathub-planted";
	run(BString("rm -f ") << kPlanted << "; mkdir -p ~/.cache/renguin && "
		"rm -f ~/.cache/renguin/flathub.flatpakrepo "
		"~/.cache/renguin/flathub.gpg && ln -s " << kPlanted
		<< " ~/.cache/renguin/flathub.flatpakrepo && ln -s " << kPlanted
		<< " ~/.cache/renguin/flathub.gpg", NULL);
	int first = -1, second = -1;
	BString added = run(BString(kManager) << " add-flathub 2>&1", &first);
	added.ReplaceAll("\n", "; ");
	run(BString(kLinux) << "rm -f $HOME/.local/share/flatpak/repo/"
		"flathub.trustedkeys.gpg' 2>&1", NULL);
	BString again = run(BString(kManager) << " add-flathub 2>&1", &second);
	again.ReplaceAll("\n", "; ");
	BString remotes = run(BString(kLinux) << "flatpak --user remotes "
		"--columns=name,url' 2>&1", NULL);
	BString remotesShown(remotes);
	remotesShown.ReplaceAll("\n", "; ");
	// Flathub's signing key imported (gpg through gpgme: R5 PR B)
	BString keys = run(BString(kLinux) << "ostree --repo=$HOME/.local/share/"
		"flatpak/repo remote gpg-list-keys flathub' 2>&1", NULL);
	// Flathub's key, by fingerprint, and no other (round 2, finding B)
	int32 keyCount = 0;
	for (int32 at = keys.FindFirst("Key: "); at >= 0;
			at = keys.FindFirst("Key: ", at + 5)) {
		if (at == 0 || keys[at - 1] == '\n')
			keyCount++;
	}
	bool keyed = keys.FindFirst("6E5C05D979C76DAF93C081354184DD4D907A7CAE")
		>= 0 && keyCount == 1;
	bool planted = access(kPlanted, F_OK) == 0;
	// files left behind (the planted links themselves do not count)
	BString leftOver = run("for f in ~/.cache/renguin/flathub.*; do "
		"[ -L \"$f\" ] || [ ! -e \"$f\" ] || echo \"$f\"; done", NULL);
	run(BString("rm -f ") << kPlanted << " ~/.cache/renguin/flathub.flatpakrepo "
		"~/.cache/renguin/flathub.gpg", NULL);
	BString keysShown(keys);
	keysShown.ReplaceAll("\n", "; ");
	report("flatpak_flathub", first == 0 && second == 0
			&& remotes.FindFirst("flathub") >= 0
			&& remotes.FindFirst("https://dl.flathub.org/repo/") >= 0
			&& keyed && !planted && leftOver.FindFirst("flathub.") < 0,
		"add %d [%s], again with the key removed %d [%s]; remotes: %s; "
		"signing key %s (%d keys) [%s]; planted link %s; files left [%s]",
		first, added.String(), second, again.String(), remotesShown.String(),
		keyed ? "Flathub's" : "not Flathub's alone", (int)keyCount,
		keysShown.String(), planted ? "followed" : "not followed",
		leftOver.Trim().String());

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
	// review of PR #116, finding 4: the sandbox's state said plainly
	run("printf 'flatpak true\\nflatpak_sandbox false\\n' "
		"> ~/config/settings/Renguin/settings", NULL);
	BString sandboxOff = run("/boot/system/apps/RenguinManager --status "
		"2>/dev/null", NULL);
	run("printf 'badge false\\nflatpak true\\nchromium_no_sandbox true\\n' "
		"> ~/config/settings/Renguin/settings", NULL);
	report("flatpak_sandbox_status",
		output.FindFirst("flatpakSandboxStatus\tFlatpak programs: off") >= 0
			&& changed.FindFirst("flatpakSandboxStatus\tFlatpak's sandbox: "
				"on") >= 0
			&& sandboxOff.FindFirst("flatpakSandboxStatus\tFlatpak's "
				"sandbox: off") >= 0,
		"default [%s], flatpak on [%s], sandbox off [%s]",
		status_line(output, "flatpakSandboxStatus").String(),
		status_line(changed, "flatpakSandboxStatus").String(),
		status_line(sandboxOff, "flatpakSandboxStatus").String());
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

/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "FlatpakModel.h"

#include "FlathubRepo.h"
#include "RenguinView.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>


namespace RenguinFlatpak {


const char* const kFlathubRepo
	= "https://dl.flathub.org/repo/flathub.flatpakrepo";

static const char* kLinux = "/boot/system/bin/linux";
static const char* kFlatpak
	= "/boot/system/non-packaged/compat/linux/usr/bin/flatpak";


bool
Available()
{
	return access(kLinux, X_OK) == 0 && access(kFlatpak, X_OK) == 0;
}


bool
SandboxEnforced()
{
	return RenguinView::SwitchValue("flatpak")
		&& RenguinView::SwitchValue("flatpak_sandbox");
}


/*!	linux /bin/sh -c '<script>' <name> <arguments>: \a script runs with
	the arguments as "$@" (no shell parses them). Its exit status (-1: it
	could not be run or did not exit), its standard output and error in
	*output.
*/
static int
run_linux(const char* script, const char* name,
	const std::vector<BString>& arguments, BString* output,
	const std::string* input = NULL)
{
	std::vector<const char*> argv;
	argv.push_back(kLinux);
	argv.push_back("/bin/sh");
	argv.push_back("-c");
	argv.push_back(script);
	argv.push_back(name);
	for (size_t i = 0; i < arguments.size(); i++)
		argv.push_back(arguments[i].String());
	argv.push_back(NULL);

	// review of PR #116: close-on-exec, so that no other program the
	// Manager starts meanwhile keeps the pipe (and this read) open
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) != 0)
		return -1;
	// review of PR #116, round 2: data for the program's standard input
	// (Flathub's key: never a file a sandboxed program could swap)
	int in[2] = { -1, -1 };
	if (input != NULL && pipe2(in, O_CLOEXEC) != 0) {
		close(fds[0]);
		close(fds[1]);
		return -1;
	}
	pid_t pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		if (input != NULL) {
			close(in[0]);
			close(in[1]);
		}
		return -1;
	}
	if (pid == 0) {
		if (input != NULL)
			dup2(in[0], 0);
		else {
			int null = open("/dev/null", O_RDONLY);
			if (null >= 0)
				dup2(null, 0);
		}
		dup2(fds[1], 1);
		dup2(fds[1], 2);
		execv(kLinux, (char* const*)argv.data());
		_exit(127);
	}
	close(fds[1]);
	if (input != NULL) {
		// small (a key): it fits the pipe before the program answers
		close(in[0]);
		size_t done = 0;
		while (done < input->size()) {
			ssize_t written = write(in[1], input->data() + done,
				input->size() - done);
			if (written < 0 && errno == EINTR)
				continue;
			if (written <= 0)
				break;
			done += written;
		}
		close(in[1]);
	}
	char buffer[4096];
	ssize_t length;
	while ((length = read(fds[0], buffer, sizeof(buffer))) > 0
		|| (length < 0 && errno == EINTR)) {
		if (length > 0 && output != NULL)
			output->Append(buffer, length);
	}
	close(fds[0]);
	int status = 0;
	pid_t waited;
	while ((waited = waitpid(pid, &status, 0)) < 0 && errno == EINTR)
		;
	if (waited != pid || !WIFEXITED(status))
		return -1;
	return WEXITSTATUS(status);
}


int
Run(const std::vector<BString>& arguments, BString* output)
{
	// the script makes the runtime directory Flatpak wants
	return run_linux("[ -n \"$XDG_RUNTIME_DIR\" ] && mkdir -p "
		"\"$XDG_RUNTIME_DIR\"; exec flatpak --user \"$@\"", "flatpak",
		arguments, output);
}


//! Tab-separated lines of \a text into \a apps (id, name, origin)
static void
parse_apps(const BString& text, std::vector<App>& apps)
{
	int32 start = 0;
	while (start < text.Length()) {
		int32 end = text.FindFirst('\n', start);
		if (end < 0)
			end = text.Length();
		BString line;
		text.CopyInto(line, start, end - start);
		start = end + 1;
		int32 tab = line.FindFirst('\t');
		if (tab <= 0)
			continue;
		App app;
		line.CopyInto(app.id, 0, tab);
		int32 second = line.FindFirst('\t', tab + 1);
		if (second < 0) {
			line.CopyInto(app.name, tab + 1, line.Length() - tab - 1);
		} else {
			line.CopyInto(app.name, tab + 1, second - tab - 1);
			line.CopyInto(app.origin, second + 1,
				line.Length() - second - 1);
		}
		// an application ID is a reverse DNS name (a dot at least)
		if (app.id.CountChars() > 0 && app.id.FindFirst('.') > 0)
			apps.push_back(app);
	}
}


status_t
List(std::vector<App>& apps, BString* error)
{
	std::vector<BString> arguments;
	arguments.push_back("list");
	arguments.push_back("--app");
	arguments.push_back("--columns=application,name,origin");
	BString output;
	if (Run(arguments, &output) != 0) {
		if (error != NULL)
			*error = output;
		return B_ERROR;
	}
	parse_apps(output, apps);
	return B_OK;
}


status_t
Search(const char* text, std::vector<App>& apps, BString* error)
{
	std::vector<BString> arguments;
	arguments.push_back("search");
	arguments.push_back("--columns=application,name,remotes");
	arguments.push_back("--");
	arguments.push_back(text);
	BString output;
	if (Run(arguments, &output) != 0) {
		if (error != NULL)
			*error = output;
		return B_ERROR;
	}
	parse_apps(output, apps);
	return B_OK;
}


static void
add_code(std::vector<BString>& codes, const char* code)
{
	for (size_t i = 0; i < codes.size(); i++) {
		if (codes[i] == code)
			return;
	}
	codes.push_back(code);
}


//! Whether \a list (";a;b;" form) has \a item, not taken away ("!item")
static bool
has_item(const BString& list, const char* item)
{
	BString wanted;
	wanted << ";" << item << ";";
	return list.FindFirst(wanted) >= 0;
}


static const char* kLinuxRoot = "/boot/system/non-packaged/compat/linux";


/*!	Review of PR #116, round 2 (finding A): \a path (absolute, as Linux
	programs name it) with its links followed, as Flatpak follows them
	when it binds a grant: in the Linux root, except under /boot, which
	is Haiku's own. "/var/tmp" is a link to the shared /tmp there.
*/
static BString
resolve_path(const BString& path)
{
	std::vector<BString> pending;
		// the names still to walk, the next one last
	auto push = [&pending](const BString& names) {
		std::vector<BString> parts;
		int32 from = 0;
		while (from <= names.Length()) {
			int32 to = names.FindFirst('/', from);
			if (to < 0)
				to = names.Length();
			BString part;
			names.CopyInto(part, from, to - from);
			if (!part.IsEmpty())
				parts.push_back(part);
			from = to + 1;
		}
		for (size_t i = parts.size(); i > 0; i--)
			pending.push_back(parts[i - 1]);
	};
	push(path);
	BString resolved;		// "" is "/"
	int links = 0;
	while (!pending.empty()) {
		BString name = pending.back();
		pending.pop_back();
		if (name == ".")
			continue;
		if (name == "..") {
			int32 slash = resolved.FindLast('/');
			if (slash >= 0)
				resolved.Truncate(slash);
			continue;
		}
		BString candidate(resolved);
		candidate << "/" << name;
		BString host(candidate);
		if (candidate != "/boot" && !candidate.StartsWith("/boot/"))
			host.Prepend(kLinuxRoot);
		struct stat st;
		char target[B_PATH_NAME_LENGTH];
		ssize_t length;
		if (links < 40 && lstat(host.String(), &st) == 0 && S_ISLNK(st.st_mode)
			&& (length = readlink(host.String(), target, sizeof(target) - 1))
				> 0) {
			links++;
			target[length] = '\0';
			if (target[0] == '/')
				resolved = "";
			push(target);
			continue;
		}
		resolved = candidate;
	}
	return resolved.IsEmpty() ? BString("/") : resolved;
}


//! Whether \a path is \a base or below it
static bool
is_under(const BString& path, const char* base)
{
	size_t length = strlen(base);
	return path == base || (path.StartsWith(base)
		&& path.Length() > (int32)length && path[length] == '/');
}


/*!	The mark of one grant, a Flatpak name or a path (~ already made
	/boot/home); NULL: none. Review of PR #116: what reaches Renga's
	settings (~/config, where the Renguin switches are: an application that
	can write them can switch its own sandbox off) or programs (/boot), the
	settings of unsandboxed Linux programs (~/.config, the shell's
	dotfiles: code they run), the cache (where the Manager once kept
	Flathub's files), and the real session bus and Wayland socket (in
	/tmp/xdg-runtime, inside the shared /tmp; /var/tmp links there).
*/
static const char*
grant_mark(const BString& entry)
{
	if (entry == "host" || entry == "host-os" || entry == "host-etc"
		|| entry == "home") {
		return entry.String();
	}
	if (entry == "xdg-config" || entry.StartsWith("xdg-config/"))
		return "linux-settings";
	if (entry == "xdg-cache" || entry.StartsWith("xdg-cache/"))
		return "cache";
	if (entry == "xdg-run" || entry.StartsWith("xdg-run/"))
		return "xdg-run";
	if (entry == "/boot/home")
		return "home";
	if (is_under(entry, "/boot/home/config"))
		return "home-config";
	if (is_under(entry, "/boot/home/.config"))
		return "linux-settings";
	if (is_under(entry, "/boot/home/.cache"))
		return "cache";
	static const char* const kDotfiles[] = { ".profile", ".ashrc",
		".bashrc", ".bash_profile", ".bash_login", ".bash_logout", ".zshrc",
		".zprofile", ".zshenv", ".zlogin", ".zlogout", ".shrc", ".kshrc",
		".mkshrc", ".cshrc", ".tcshrc", ".login", ".logout" };
	for (size_t i = 0; i < sizeof(kDotfiles) / sizeof(kDotfiles[0]); i++) {
		BString dotfile("/boot/home/");
		dotfile << kDotfiles[i];
		if (is_under(entry, dotfile.String()))
			return "linux-settings";
	}
	if (is_under(entry, "/boot"))
		return "boot";
	if (is_under(entry, "/tmp") || is_under(entry, "/var/tmp"))
		return "tmp";
	if (entry == "/var")
		return "var";
	return NULL;
}


//! The mark for one filesystems= entry ("": none)
static BString
filesystem_mark(BString entry)
{
	if (entry.IsEmpty() || entry[0] == '!')
		return BString();
	BString suffix;
	int32 colon = entry.FindLast(':');
	if (colon > 0) {
		BString mode;
		entry.CopyInto(mode, colon + 1, entry.Length() - colon - 1);
		if (mode == "ro")
			suffix = ":ro";
		entry.Truncate(colon);
	}
	if (entry.Length() > 1 && entry.EndsWith("/"))
		entry.Truncate(entry.Length() - 1);
	if (entry == "~")
		entry = "/boot/home";
	else if (entry.StartsWith("~/"))
		entry.Replace("~", "/boot/home", 1);
	const char* code = grant_mark(entry);
	if (code == NULL && entry.StartsWith("/")) {
		// the place Flatpak binds, its links followed (finding A)
		BString resolved = resolve_path(entry);
		code = grant_mark(resolved);
	}
	if (code == NULL)
		return BString();
	BString mark(code);
	mark << suffix;
	return mark;
}


void
NotConfined(const BString& permissions, std::vector<BString>& codes)
{
	codes.clear();
	BString section;
	int32 start = 0;
	while (start <= permissions.Length()) {
		int32 end = permissions.FindFirst('\n', start);
		if (end < 0)
			end = permissions.Length();
		BString line;
		permissions.CopyInto(line, start, end - start);
		line.Trim();
		start = end + 1;
		if (line.IsEmpty() || line[0] == '#')
			continue;
		if (line[0] == '[') {
			section = line;
			continue;
		}
		int32 equals = line.FindFirst('=');
		if (equals < 0)
			continue;
		BString key, values;
		line.CopyInto(key, 0, equals);
		line.CopyInto(values, equals + 1, line.Length() - equals - 1);
		key.Trim();
		values.Trim();
		if (section == "[Session Bus Policy]"
			|| section == "[System Bus Policy]") {
			if (values == "none")
				continue;
			// finding 9: org.freedesktop.Flatpak's Development interface
			// starts programs on the host (flatpak-spawn --host)
			if (section == "[Session Bus Policy]"
				&& (key == "org.freedesktop.Flatpak"
					|| key.StartsWith("org.freedesktop.Flatpak."))) {
				add_code(codes, "flatpak-spawn");
			} else {
				add_code(codes, section == "[Session Bus Policy]"
					? "session-bus-names" : "system-bus-names");
			}
			continue;
		}
		if (section != "[Context]")
			continue;
		// each value ends with ';'; a leading '!' takes the right away
		BString list(";");
		list << values;
		if (!list.EndsWith(";"))
			list << ";";
		if (key == "shared") {
			// finding 9: one network stack, the host's loopback (security
			// model section 4.4)
			if (has_item(list, "network"))
				add_code(codes, "network");
		} else if (key == "sockets") {
			static const char* const kSockets[][2] = {
				{ "wayland", "wayland" }, { "x11", "x11" },
				{ "fallback-x11", "x11" }, { "pulseaudio", "pulseaudio" },
				{ "session-bus", "session-bus" },
				{ "system-bus", "system-bus" } };
			for (size_t i = 0; i < sizeof(kSockets) / sizeof(kSockets[0]);
					i++) {
				if (has_item(list, kSockets[i][0]))
					add_code(codes, kSockets[i][1]);
			}
		} else if (key == "devices") {
			if (has_item(list, "all"))
				add_code(codes, "devices");
			// finding 9: input devices are not on an allowlist yet
			if (has_item(list, "input"))
				add_code(codes, "devices-input");
		} else if (key == "filesystems") {
			int32 from = 0;
			while (from < values.Length()) {
				int32 to = values.FindFirst(';', from);
				if (to < 0)
					to = values.Length();
				BString entry;
				values.CopyInto(entry, from, to - from);
				entry.Trim();
				from = to + 1;
				BString mark = filesystem_mark(entry);
				if (!mark.IsEmpty())
					add_code(codes, mark.String());
			}
		}
	}
}


status_t
Permissions(const char* id, BString& text)
{
	std::vector<BString> arguments;
	arguments.push_back("info");
	arguments.push_back("--show-permissions");
	arguments.push_back("--");
	arguments.push_back(id);
	return Run(arguments, &text) == 0 ? B_OK : B_ERROR;
}


status_t
Preview(const char* remote, const char* id, BString& metadata)
{
	// review of PR #116, finding 3: the permissions an application asks
	// for, from its remote, before it is installed
	std::vector<BString> arguments;
	arguments.push_back("remote-info");
	arguments.push_back("--show-metadata");
	arguments.push_back("--");
	arguments.push_back(remote);
	arguments.push_back(id);
	return Run(arguments, &metadata) == 0 ? B_OK : B_ERROR;
}


status_t
Install(const char* remote, const char* id, BString& output)
{
	std::vector<BString> arguments;
	arguments.push_back("install");
	arguments.push_back("--noninteractive");
	arguments.push_back("-y");
	arguments.push_back("--");
	arguments.push_back(remote);
	arguments.push_back(id);
	return Run(arguments, &output) == 0 ? B_OK : B_ERROR;
}


status_t
Remove(const char* id, BString& output)
{
	std::vector<BString> arguments;
	arguments.push_back("uninstall");
	arguments.push_back("--noninteractive");
	arguments.push_back("-y");
	arguments.push_back("--");
	arguments.push_back(id);
	return Run(arguments, &output) == 0 ? B_OK : B_ERROR;
}


/*!	Base64 \a text (the .flatpakrepo's GPGKey=) into \a data (binary: a
	std::string, as BString::Append() stops at a NUL byte)
*/
static bool
decode_base64(const char* text, std::string& data)
{
	static const char kAlphabet[]
		= "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	uint32 bits = 0;
	int count = 0;
	for (const char* c = text; *c != '\0' && *c != '\n'; c++) {
		if (*c == '=')
			break;
		const char* found = strchr(kAlphabet, *c);
		if (found == NULL)
			return false;
		bits = (bits << 6) | (uint32)(found - kAlphabet);
		count += 6;
		if (count >= 8) {
			count -= 8;
			data.push_back((char)((bits >> count) & 0xff));
		}
	}
	return !data.empty();
}


// Flathub's signing key (FlathubRepo.h), and when it expires: 2027-06-14
// (its copy here and the harness's pin need a newer one by then)
static const char* kFlathubFingerprint
	= "6E5C05D979C76DAF93C081354184DD4D907A7CAE";
static const time_t kFlathubKeyExpires = 1812931200;


FlathubKey
FlathubKeyState(BString* listing)
{
	std::vector<BString> none;
	BString keys;
	if (run_linux("exec ostree --repo=\"${FLATPAK_USER_DIR:-$HOME/.local/"
			"share/flatpak}/repo\" remote gpg-list-keys flathub", "ostree",
			none, &keys) != 0) {
		keys = "";
	}
	if (listing != NULL)
		*listing = keys;
	// one "Key: <fingerprint>" line per key
	int32 count = 0;
	bool flathub = false;
	int32 start = 0;
	while (start < keys.Length()) {
		int32 end = keys.FindFirst('\n', start);
		if (end < 0)
			end = keys.Length();
		BString line;
		keys.CopyInto(line, start, end - start);
		start = end + 1;
		if (!line.StartsWith("Key:"))
			continue;
		count++;
		line.Remove(0, 4);
		line.Trim();
		if (line == kFlathubFingerprint)
			flathub = true;
	}
	if (count == 0)
		return kFlathubKeyMissing;
	if (count != 1 || !flathub)
		return kFlathubKeyOther;
	if (time(NULL) >= kFlathubKeyExpires)
		return kFlathubKeyExpired;
	return kFlathubKeyOK;
}


status_t
AddFlathub(const char* source, BString& output)
{
	// there already: not added again (flatpak would read the remote's own
	// keyring, which may be the part that is gone)
	std::vector<BString> remotes;
	remotes.push_back("remotes");
	remotes.push_back("--columns=name");
	BString names;
	Run(remotes, &names);
	names.Prepend("\n");
	names << "\n";
	if (names.FindFirst("\nflathub\n") < 0) {
		// review of PR #116, round 2 (finding B): no file of the Manager's
		// own (a program granted the cache could swap one): Flathub by its
		// URL, its key below from the Manager's pinned copy, on standard
		// input; a source the user names is read as given
		std::vector<BString> arguments;
		arguments.push_back("remote-add");
		arguments.push_back("--if-not-exists");
		if (source == NULL) {
			arguments.push_back("--title=Flathub");
			arguments.push_back("--");
			arguments.push_back("flathub");
			arguments.push_back("https://dl.flathub.org/repo/");
		} else {
			arguments.push_back("--");
			arguments.push_back("flathub");
			arguments.push_back(source);
		}
		Run(arguments, &output);
		// (flatpak can say it could not reach Flathub and still add it)
		names = "";
		Run(remotes, &names);
		names.Prepend("\n");
		names << "\n";
		if (names.FindFirst("\nflathub\n") < 0)
			return B_ERROR;
	}

	FlathubKey state = FlathubKeyState();
	if (state == kFlathubKeyMissing) {
		const char* key = strstr(kFlathubRepoFile, "\nGPGKey=");
		std::string keyData;
		if (key == NULL || !decode_base64(key + 8, keyData)) {
			output << "\ncannot read Flathub's signing key";
			return B_ERROR;
		}
		std::vector<BString> none;
		run_linux("exec ostree --repo=\"${FLATPAK_USER_DIR:-$HOME/.local/"
			"share/flatpak}/repo\" remote gpg-import --stdin flathub",
			"ostree", none, &output, &keyData);
		state = FlathubKeyState();
	}
	switch (state) {
		case kFlathubKeyOK:
			return B_OK;
		case kFlathubKeyExpired:
			output << "\nFlathub's signing key has expired (2027-06-14): "
				"Renga needs an update with its new one.";
			return B_ERROR;
		case kFlathubKeyOther:
			output << "\nThe flathub remote has signing keys other than "
				"Flathub's (" << kFlathubFingerprint << ").";
			return B_ERROR;
		default:
			output << "\nFlathub's signing key could not be imported.";
			return B_ERROR;
	}
}


}	// namespace RenguinFlatpak

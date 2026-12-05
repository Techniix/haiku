/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "FlatpakModel.h"

#include "FlathubRepo.h"
#include "RenguinView.h"

#include <RuntimeDirectory.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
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


static const char* kLinuxRoot = "/boot/system/non-packaged/compat/linux";
static const char* kHome = "/boot/home";
	// the Linux programs' home (linux.cpp: HOME, Haiku's)


/*!	Review of PR #116, rounds 2-4: \a path (absolute, as Linux programs
	name it) with its links followed into \a _resolved, as Flatpak follows
	them when it binds a grant, and as Renguin resolves it: in the Linux
	root, except under /boot, which is Haiku's own, and except a first name
	the root does not have, which falls through to Haiku's tree (path.cpp:
	/tmp, Haiku's link to /boot/system/cache/tmp; /system; /packages).
	Once in Haiku's tree, the rest is Haiku's. A name that does not exist
	ends the walk (the rest is taken as written). Round 4: fails closed
	(false) on more than 40 links, a link that cannot be read or is too
	long, or any other error.
*/
static bool
resolve_path(const BString& path, BString& _resolved)
{
	std::vector<BString> pending;
		// the names still to walk, the next one last
	auto push = [&pending](const char* names) {
		std::vector<BString> parts;
		const char* from = names;
		while (*from != '\0') {
			const char* to = strchr(from, '/');
			size_t length = to != NULL ? (size_t)(to - from) : strlen(from);
			if (length > 0)
				parts.push_back(BString(from, length));
			from += length;
			if (*from == '/')
				from++;
		}
		for (size_t i = parts.size(); i > 0; i--)
			pending.push_back(parts[i - 1]);
	};
	push(path.String());
	BString resolved;		// "" is "/"
	bool haiku = false;		// resolved is a path in Haiku's tree
	bool missing = false;	// a name on the way does not exist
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
		if (missing) {
			resolved = candidate;
			continue;
		}
		if (candidate == "/boot" || candidate.StartsWith("/boot/"))
			haiku = true;
		BString host(candidate);
		struct stat st;
		if (!haiku) {
			host.Prepend(kLinuxRoot);
			if (resolved.IsEmpty() && lstat(host.String(), &st) != 0) {
				// a first name the root lacks: Haiku's
				haiku = true;
				host = candidate;
			}
		}
		if (lstat(host.String(), &st) != 0) {
			if (errno != ENOENT)
				return false;
			missing = true;
			resolved = candidate;
			continue;
		}
		if (!S_ISLNK(st.st_mode)) {
			resolved = candidate;
			continue;
		}
		if (++links > 40)
			return false;
		char target[B_PATH_NAME_LENGTH];
		ssize_t length = readlink(host.String(), target, sizeof(target));
		if (length <= 0 || length >= (ssize_t)sizeof(target))
			return false;
		target[length] = '\0';
		if (target[0] == '/') {
			// an absolute target is in the link's own tree: a Linux
			// link's a Linux path (it may fall through again), a Haiku
			// link's a Haiku path
			resolved = "";
		}
		push(target);
	}
	_resolved = resolved.IsEmpty() ? BString("/") : resolved;
	return true;
}


//! Whether \a path is \a base or below it
static bool
is_under(const BString& path, const char* base)
{
	size_t length = strlen(base);
	if (strcmp(base, "/") == 0)
		return path.StartsWith("/");
	return path == base || (path.StartsWith(base)
		&& path.Length() > (int32)length && path[length] == '/');
}


/*!	The runtime directory as Linux programs get it: linux.cpp's
	(review of PR #116, round 4), the user's own
	/boot/system/var/run/user/<uid> since fix/xdg-runtime-private
	(RuntimeDirectory.h)
*/
static BString
runtime_dir()
{
	char path[B_PATH_NAME_LENGTH];
	get_runtime_directory(path, sizeof(path));
	return BString(path);
}


/*!	Round 4: below the home, but in ~/config (Renga's settings), or in a
	hidden name (~/.config, ~/.cache, ~/.local, a dotfile, another app's
	~/.var/app/...): no safe folder can be there
*/
static bool
hidden_in_home(const BString& path)
{
	if (!is_under(path, kHome) || path == kHome)
		return false;
	BString rest(path.String() + strlen(kHome) + 1);
	if (rest == "config" || rest.StartsWith("config/"))
		return true;
	if (rest.StartsWith(".") || rest.FindFirst("/.") >= 0)
		return true;
	return false;
}


/*!	Review of PR #116, rounds 3-4: the folders a grant may name and stay
	confined (a fixed list, the design fails closed), where Flatpak finds
	them: ~/.config/user-dirs.dirs, read as GLib reads it ($HOME expanded,
	the quoted value), and these defaults for the ones it does not name
*/
static const char* const kSafeFolders[][3] = {
	{ "xdg-desktop", "Desktop", "DESKTOP" },
	{ "xdg-documents", "Documents", "DOCUMENTS" },
	{ "xdg-download", "Downloads", "DOWNLOAD" },
	{ "xdg-music", "Music", "MUSIC" },
	{ "xdg-pictures", "Pictures", "PICTURES" },
	{ "xdg-public-share", "Public", "PUBLICSHARE" },
	{ "xdg-templates", "Templates", "TEMPLATES" },
	{ "xdg-videos", "Videos", "VIDEOS" } };
static const size_t kSafeFolderCount
	= sizeof(kSafeFolders) / sizeof(kSafeFolders[0]);


//! The folders' locations (as written; kSafeFolders' order)
static std::vector<BString>
folder_locations()
{
	std::vector<BString> locations;
	for (size_t i = 0; i < kSafeFolderCount; i++) {
		BString location(kHome);
		location << "/" << kSafeFolders[i][1];
		locations.push_back(location);
	}
	BString file(kHome);
	file << "/.config/user-dirs.dirs";
	FILE* dirs = fopen(file.String(), "r");
	if (dirs == NULL)
		return locations;
	char line[1024];
	while (fgets(line, sizeof(line), dirs) != NULL) {
		// GLib's load_user_special_dirs(): XDG_<NAME>_DIR="$HOME/..." or
		// "/..."
		char* p = line;
		while (*p == ' ' || *p == '\t')
			p++;
		if (strncmp(p, "XDG_", 4) != 0)
			continue;
		p += 4;
		size_t index = kSafeFolderCount;
		for (size_t i = 0; i < kSafeFolderCount; i++) {
			size_t length = strlen(kSafeFolders[i][2]);
			if (strncmp(p, kSafeFolders[i][2], length) == 0
				&& strncmp(p + length, "_DIR", 4) == 0) {
				index = i;
				p += length + 4;
				break;
			}
		}
		if (index == kSafeFolderCount)
			continue;
		while (*p == ' ' || *p == '\t')
			p++;
		if (*p != '=')
			continue;
		p++;
		while (*p == ' ' || *p == '\t')
			p++;
		if (*p != '"')
			continue;
		p++;
		bool relative = false;
		if (strncmp(p, "$HOME", 5) == 0) {
			p += 5;
			relative = true;
			if (*p == '/')
				p++;
			else if (*p != '"' && *p != '\0')
				continue;
		} else if (*p != '/')
			continue;
		char* end = p;
		while (*end != '\0' && *end != '"') {
			if (*end == '\\' && end[1] != '\0')
				end++;
			end++;
		}
		BString value(p, end - p);
		if (value.Length() > 1 && value.EndsWith("/"))
			value.Truncate(value.Length() - 1);
		BString location;
		if (relative) {
			location = kHome;
			if (!value.IsEmpty())
				location << "/" << value;
		} else
			location = value;
		locations[index] = location;
	}
	fclose(dirs);
	return locations;
}


/*!	A grant as a path (\a _path, "" for an unknown name), and the reason
	its name gives when it is not confined (\a _reason, "" when its path
	decides)
*/
static void
expand_grant(const BString& entry, const std::vector<BString>& folders,
	BString& _path, BString& _reason)
{
	_path = "";
	_reason = "";
	BString base(entry);
	BString rest;
	int32 slash = entry.FindFirst('/');
	if (slash > 0) {
		entry.CopyInto(base, 0, slash);
		entry.CopyInto(rest, slash, entry.Length() - slash);
	}
	if (entry.StartsWith("/")) {
		_path = entry;
		return;
	}
	if (base == "~") {
		_path << kHome << rest;
		return;
	}
	for (size_t i = 0; i < kSafeFolderCount; i++) {
		if (base == kSafeFolders[i][0]) {
			_path << folders[i] << rest;
			return;
		}
	}
	if (base == "home") {
		_path << kHome << rest;
		_reason = "home";
	} else if (base == "host" || base == "host-root") {
		_path << "/" << (rest.IsEmpty() ? "" : rest.String() + 1);
		_reason = base;
	} else if (base == "host-os") {
		_path << "/usr" << rest;
		_reason = base;
	} else if (base == "host-etc") {
		_path << "/etc" << rest;
		_reason = base;
	} else if (base == "xdg-run") {
		_path << runtime_dir() << rest;
		_reason = "xdg-run";
	} else if (base == "xdg-cache") {
		_path << kHome << "/.cache" << rest;
		_reason = "cache";
	} else if (base == "xdg-config") {
		_path << kHome << "/.config" << rest;
		_reason = "linux-settings";
	} else if (base == "xdg-data") {
		_path << kHome << "/.local/share" << rest;
		_reason = "data";
	} else
		_reason = "other";
}


//! The reason a path (its links followed) is not confined
static const char*
path_reason(const BString& path)
{
	if (is_under(path, runtime_dir().String()))
		return "xdg-run";
	// review of PR #121 (B): a folder above it holds it too (/ aside,
	// which is "host-root")
	if (path != "/" && is_under(runtime_dir(), path.String()))
		return "xdg-run";
	if (path == kHome)
		return "home";
	if (is_under(path, "/boot/home/config"))
		return "home-config";
	if (is_under(path, "/boot/home/.config"))
		return "linux-settings";
	static const char* const kDotfiles[] = { ".profile", ".ashrc",
		".bashrc", ".bash_profile", ".bash_login", ".bash_logout", ".zshrc",
		".zprofile", ".zshenv", ".zlogin", ".zlogout", ".shrc", ".kshrc",
		".mkshrc", ".cshrc", ".tcshrc", ".login", ".logout" };
	for (size_t i = 0; i < sizeof(kDotfiles) / sizeof(kDotfiles[0]); i++) {
		BString dotfile("/boot/home/");
		dotfile << kDotfiles[i];
		if (is_under(path, dotfile.String()))
			return "linux-settings";
	}
	if (is_under(path, "/boot/home/.cache"))
		return "cache";
	if (is_under(path, "/boot/home/.local"))
		return "data";
	if (is_under(path, kHome))
		return "home";
	if (is_under(path, "/boot/system/cache/tmp") || is_under(path, "/tmp")
		|| is_under(path, "/var/tmp")) {
		return "tmp";
	}
	if (is_under(path, "/boot/system") || is_under(path, "/system")
		|| is_under(path, "/packages")) {
		return "system";
	}
	if (is_under(path, "/boot"))
		return "boot";
	if (path == "/var")
		return "var";
	if (is_under(path, "/run"))
		return "run";
	if (path == "/")
		return "host-root";
	if (path.StartsWith("/"))
		return "linux-system";
	return "other";
}


//! Whether the place \a path (as Linux programs name it) exists
static bool
place_exists(const BString& path)
{
	BString host(path);
	if (path != "/boot" && !path.StartsWith("/boot/"))
		host.Prepend(kLinuxRoot);
	struct stat st;
	return lstat(host.String(), &st) == 0;
}


struct grant_info {
	BString	written;
	BString	resolved;		// "" for an unknown name or a failed walk
	BString	reason;			// "" when confined
	bool	readOnly;
	bool	mayChange;		// round 4: inside the app's own folder
};


/*!	The marks of one filesystems= value (rounds 3-4: an allowlist). A grant
	is confined only inside a safe folder or the application's own
	~/.var/app/<id> (\a appID), its links followed through the Linux root
	and Haiku's tree. A safe folder counts only where it really is: below
	the home, not the home itself, not in ~/config or a hidden name
	(hidden_in_home()). Every other grant is marked with the best reason
	there is. A confined grant nested under another writable grant, not
	there yet, or below the application's own folder, "may-change": a link
	can take its place before Flatpak binds it (the real fix, refusing such
	binds where they are made, is a follow-up). Each mark:
	"<reason>\t<grant>\t<where it leads>\t<rw|ro>".
*/
static void
filesystem_marks(const BString& values, const char* appID,
	std::vector<BString>& codes)
{
	std::vector<BString> folders = folder_locations();
	std::vector<BString> safeFolders;
	for (size_t i = 0; i < folders.size(); i++) {
		BString real;
		if (resolve_path(folders[i], real) && is_under(real, kHome)
			&& real != kHome && !hidden_in_home(real)) {
			safeFolders.push_back(real);
		}
	}
	BString own;
	bool haveOwn = false;
	if (appID != NULL && appID[0] != '\0' && strchr(appID, '/') == NULL
		&& strcmp(appID, "..") != 0 && strcmp(appID, ".") != 0) {
		BString ownPath(kHome);
		ownPath << "/.var/app/" << appID;
		haveOwn = resolve_path(ownPath, own) && own == ownPath;
	}

	std::vector<grant_info> grants;
	int32 from = 0;
	while (from < values.Length()) {
		int32 to = values.FindFirst(';', from);
		if (to < 0)
			to = values.Length();
		BString entry;
		values.CopyInto(entry, from, to - from);
		entry.Trim();
		from = to + 1;
		if (entry.IsEmpty() || entry[0] == '!')
			continue;
		grant_info grant;
		grant.readOnly = false;
		grant.mayChange = false;
		int32 colon = entry.FindLast(':');
		if (colon > 0) {
			BString mode;
			entry.CopyInto(mode, colon + 1, entry.Length() - colon - 1);
			if (mode == "ro" || mode == "rw" || mode == "create") {
				grant.readOnly = mode == "ro";
				entry.Truncate(colon);
			}
		}
		if (entry.Length() > 1 && entry.EndsWith("/"))
			entry.Truncate(entry.Length() - 1);
		grant.written = entry;
		BString path, reason;
		expand_grant(entry, folders, path, reason);
		if (!path.IsEmpty() && !resolve_path(path, grant.resolved)) {
			grant.resolved = "";
			reason = "other";		// round 4: fails closed
		}
		grant.reason = reason;
		if (grant.reason.IsEmpty()) {
			bool safe = false;
			if (!hidden_in_home(grant.resolved)) {
				for (size_t i = 0; i < safeFolders.size(); i++) {
					if (is_under(grant.resolved, safeFolders[i].String()))
						safe = true;
				}
			}
			if (haveOwn && is_under(grant.resolved, own.String())) {
				safe = true;
				grant.mayChange = grant.resolved != own;
			}
			if (!safe)
				grant.reason = path_reason(grant.resolved);
		}
		grants.push_back(grant);
	}
	for (size_t i = 0; i < grants.size(); i++) {
		grant_info& grant = grants[i];
		if (grant.reason.IsEmpty()) {
			// confined: unless it can change before Flatpak binds it
			bool nested = grant.mayChange;
			for (size_t j = 0; j < grants.size(); j++) {
				if (j != i && !grants[j].readOnly
					&& !grants[j].resolved.IsEmpty()
					&& grants[j].resolved != grant.resolved
					&& is_under(grant.resolved,
						grants[j].resolved.String())) {
					nested = true;
				}
			}
			if (!nested && place_exists(grant.resolved))
				continue;
			grant.reason = "may-change";
		}
		BString mark(grant.reason);
		mark << "\t" << grant.written << "\t"
			<< (grant.resolved.IsEmpty() ? "-" : grant.resolved.String())
			<< "\t" << (grant.readOnly ? "ro" : "rw");
		add_code(codes, mark.String());
	}
}


//! The items of a ";"-list value, rights taken away ("!x") left out
static std::vector<BString>
list_items(const BString& values)
{
	std::vector<BString> items;
	int32 from = 0;
	while (from < values.Length()) {
		int32 to = values.FindFirst(';', from);
		if (to < 0)
			to = values.Length();
		BString item;
		values.CopyInto(item, from, to - from);
		item.Trim();
		from = to + 1;
		if (!item.IsEmpty() && item[0] != '!')
			items.push_back(item);
	}
	return items;
}


//! "other\t<key>=<item>": what the Manager does not know (round 4)
static void
add_other(std::vector<BString>& codes, const BString& key,
	const BString& item)
{
	BString mark("other\t");
	mark << key << "=" << item;
	add_code(codes, mark.String());
}


void
NotConfined(const BString& permissions, std::vector<BString>& codes,
	const char* appID)
{
	codes.clear();
	BString section;
	bool knownSection = true;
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
			// round 4: a section the Manager does not know is marked
			knownSection = section == "[Context]"
				|| section == "[Session Bus Policy]"
				|| section == "[System Bus Policy]"
				|| section == "[Environment]" || section == "[Application]"
				|| section == "[Runtime]" || section == "[Build]"
				|| section == "[Instance]" || section == "[ExtensionOf]"
				|| section == "[Extra Data]"
				|| section.StartsWith("[Extension ");
			if (!knownSection) {
				BString mark("other\t");
				mark << section;
				add_code(codes, mark.String());
			}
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
		if (key == "filesystems") {
			filesystem_marks(values, appID, codes);
			continue;
		}
		if (key == "persistent" || key == "unset-environment")
			continue;		// in the app's own folder; its environment
		if (key != "shared" && key != "sockets" && key != "devices"
			&& key != "features") {
			// a key the Manager does not know (round 4)
			BString mark("other\t");
			mark << key;
			add_code(codes, mark.String());
			continue;
		}
		std::vector<BString> items = list_items(values);
		for (size_t i = 0; i < items.size(); i++) {
			const BString& item = items[i];
			if (key == "shared") {
				// network: one stack, the host's loopback (section 4.4);
				// ipc: the host's System V IPC (round 4)
				if (item == "network" || item == "ipc")
					add_code(codes, item.String());
				else
					add_other(codes, key, item);
			} else if (key == "sockets") {
				// round 4: none is confined on Renga yet
				if (item == "wayland" || item == "inherit-wayland-socket")
					add_code(codes, "wayland");
				else if (item == "x11" || item == "fallback-x11")
					add_code(codes, "x11");
				else if (item == "pulseaudio" || item == "session-bus"
					|| item == "system-bus" || item == "ssh-auth"
					|| item == "gpg-agent" || item == "cups"
					|| item == "pcsc") {
					add_code(codes, item.String());
				} else
					add_other(codes, key, item);
			} else if (key == "devices") {
				// round 4: every device (no render node reviewed yet)
				if (item == "all")
					add_code(codes, "devices");
				else if (item == "input" || item == "dri" || item == "kvm"
					|| item == "shm" || item == "usb") {
					BString mark("devices-");
					mark << item;
					add_code(codes, mark.String());
				} else
					add_other(codes, key, item);
			} else if (key == "features") {
				if (item == "multiarch" || item == "per-app-dev-shm")
					continue;	// 32-bit libraries; a /dev/shm of the app's
				if (item == "devel" || item == "bluetooth"
					|| item == "canbus") {
					BString mark("feature-");
					mark << item;
					add_code(codes, mark.String());
				} else
					add_other(codes, key, item);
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

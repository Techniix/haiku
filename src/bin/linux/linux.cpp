/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	linux: a shell, or one command, inside Renguin's Linux root
	(/boot/system/non-packaged/compat/linux), with a clean Linux environment.

	Started from a Haiku shell, a Linux program used to inherit Haiku's
	environment: PATH found Haiku's own tools first (Haiku's wget instead of
	Alpine's), and ip, apk or nslookup were "not found". This command starts
	the Linux root's login shell (the user's shell from the root's
	/etc/passwd, otherwise /bin/sh) or runs one command, with:
	  PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin,
	  HOME, TERM, USER and LOGNAME from Haiku (defaults when unset),
	  LANG, LANGUAGE and the formatting LC_* from Haiku's Locale settings
	  in the form Linux C libraries know (see linux_locale_environment()),
	  XDG_RUNTIME_DIR=/boot/system/var/run/user/<uid> (the user's own, 0700;
	  fix/xdg-runtime-private) and WAYLAND_DISPLAY=wayland-0 (Renga's
	  Wayland compositor), DBUS_SESSION_BUS_ADDRESS and (batch 12)
	  DBUS_SYSTEM_BUS_ADDRESS (both Renga's session bus),
	  PULSE_SERVER=unix:$XDG_RUNTIME_DIR/pulse/native (batch 19, R10:
	  Renga's PulseAudio-protocol server, pulse_server), SHELL.
	The interactive shell shows that it is Linux: the Terminal window is
	titled "Linux (Renguin)", a line says so at start-up, and the prompt
	starts with a coloured "[linux]" (/etc/profile.d/renga.sh in the root,
	written if it is missing).

	Without a Linux root it says how to get one; "linux --setup" downloads
	Alpine Linux's minirootfs (pinned version and SHA-256), unpacks it,
	makes its absolute links relative (Haiku programs see the root through
	Haiku's VFS), leaves /tmp out (Linux programs share Haiku's /tmp), and
	links /etc/resolv.conf to Haiku's network settings.
*/


#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <FindDirectory.h>
#include <Path.h>
#include <driver_settings.h>
#include <FormattingConventions.h>
#include <Locale.h>
#include <LocaleRoster.h>
#include <Message.h>
#include <RuntimeDirectory.h>
#include <String.h>


static const char* kRoot = "/boot/system/non-packaged/compat/linux";
static const char* kRenguinModule
	= "/boot/system/add-ons/kernel/personalities/renguin";
static const char* kLinuxPath
	= "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";

// The Linux root "linux --setup" installs (the harness's own root is the
// same release: 3rdparty/ce/tests/renguin/root/alpine.pins).
static const char* kAlpineRelease = "3.24.4";
static const char* kAlpineURL = "https://dl-cdn.alpinelinux.org/alpine/v3.24/"
	"releases/x86_64/alpine-minirootfs-3.24.4-x86_64.tar.gz";
static const char* kAlpineSHA256
	= "cdaa38cb8de3537967ee5b6c9b6cd00cc962da2b018e6eea48696bb274923012";

static const char* kProfileScript =
	"# Written by Renga's \"linux\" command: shows that this shell runs\n"
	"# Linux programs (Renguin), with a coloured [linux] before the prompt.\n"
	"case $- in\n"
	"	*i*) PS1='\\[\\033[1;32m\\][linux]\\[\\033[0m\\] \\u@\\h:\\w\\$ ' ;;\n"
	"esac\n";


static std::string
root_path(const char* linuxPath)
{
	return std::string(kRoot) + linuxPath;
}


static bool
exists(const std::string& path)
{
	struct stat st;
	return lstat(path.c_str(), &st) == 0;
}


static bool
root_installed()
{
	return exists(root_path("/bin/sh"));
}


static int
run(const std::string& command)
{
	int status = system(command.c_str());
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}


//! Absolute links inside \a directory become relative ones (recursively).
static void
make_links_relative(const std::string& root, const std::string& directory)
{
	DIR* dir = opendir((root + directory).c_str());
	if (dir == NULL)
		return;
	while (dirent* entry = readdir(dir)) {
		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
			continue;
		std::string linuxPath = directory + "/" + entry->d_name;
		std::string hostPath = root + linuxPath;
		struct stat st;
		if (lstat(hostPath.c_str(), &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			make_links_relative(root, linuxPath);
			continue;
		}
		if (!S_ISLNK(st.st_mode))
			continue;
		char target[PATH_MAX];
		ssize_t length = readlink(hostPath.c_str(), target, sizeof(target) - 1);
		if (length <= 0 || target[0] != '/')
			continue;
		target[length] = '\0';
		// from the link's directory up to the root, then down to the target
		std::string relative;
		for (size_t i = 1; i < directory.size() + 1; i++) {
			if (i == directory.size() || directory[i] == '/')
				relative += "../";
		}
		if (directory.empty())
			relative = "";
		relative += target + 1;
		if (relative.empty())
			relative = ".";
		unlink(hostPath.c_str());
		symlink(relative.c_str(), hostPath.c_str());
	}
	closedir(dir);
}


static int
setup()
{
	if (root_installed()) {
		printf("A Linux root is already installed in %s.\n", kRoot);
		return 0;
	}
	printf("Getting a Linux root: Alpine Linux %s (minirootfs, about 4 MB)\n"
		"from %s\n", kAlpineRelease, kAlpineURL);
	std::string archive = "/tmp/renga-linux-root.tar.gz";
	if (run("curl -fL --retry 3 -o " + archive + " '" + kAlpineURL + "'") != 0
		&& run("wget -O " + archive + " '" + kAlpineURL + "'") != 0) {
		fprintf(stderr, "linux: the download failed; check the network "
			"connection and try \"linux --setup\" again.\n");
		return 1;
	}
	FILE* sum = popen(("sha256sum " + archive).c_str(), "r");
	char line[256] = "";
	if (sum != NULL) {
		if (fgets(line, sizeof(line), sum) == NULL)
			line[0] = '\0';
		pclose(sum);
	}
	if (strncmp(line, kAlpineSHA256, strlen(kAlpineSHA256)) != 0) {
		fprintf(stderr, "linux: the download does not match its SHA-256 "
			"(want %s); not installed.\n", kAlpineSHA256);
		unlink(archive.c_str());
		return 1;
	}
	if (run(std::string("mkdir -p ") + kRoot + " && tar -xzf " + archive
			+ " -C " + kRoot) != 0) {
		fprintf(stderr, "linux: unpacking into %s failed.\n", kRoot);
		unlink(archive.c_str());
		return 1;
	}
	unlink(archive.c_str());
	make_links_relative(kRoot, "");
	run(std::string("rm -rf ") + kRoot + "/tmp " + kRoot + "/var/tmp");
	unlink(root_path("/etc/resolv.conf").c_str());
	symlink("/boot/system/settings/network/resolv.conf",
		root_path("/etc/resolv.conf").c_str());
	printf("Done: Alpine Linux %s in %s.\n"
		"Install more with \"apk add <package>\" in the Linux shell.\n",
		kAlpineRelease, kRoot);
	return 0;
}


static void
print_missing_root()
{
	fprintf(stderr,
		"No Linux root is installed (%s).\n"
		"Get one with:  linux --setup\n"
		"(Alpine Linux %s's minirootfs, about 4 MB, from alpinelinux.org.)\n",
		kRoot, kAlpineRelease);
}


static void
write_profile_script()
{
	std::string path = root_path("/etc/profile.d/renga.sh");
	if (exists(path) || !exists(root_path("/etc/profile.d")))
		return;
	FILE* file = fopen(path.c_str(), "w");
	if (file == NULL)
		return;
	fputs(kProfileScript, file);
	fclose(file);
}


//! The user's shell in the Linux root's /etc/passwd, else /bin/sh.
static std::string
login_shell()
{
	FILE* passwd = fopen(root_path("/etc/passwd").c_str(), "r");
	std::string shell = "/bin/sh";
	if (passwd == NULL)
		return shell;
	char line[512];
	uid_t uid = getuid();
	while (fgets(line, sizeof(line), passwd) != NULL) {
		// name:password:uid:gid:gecos:home:shell
		char* fields[7] = {};
		char* cursor = line;
		int count = 0;
		while (count < 7) {
			fields[count++] = cursor;
			char* colon = strchr(cursor, ':');
			if (colon == NULL)
				break;
			*colon = '\0';
			cursor = colon + 1;
		}
		if (count < 7 || (uid_t)atoi(fields[2]) != uid)
			continue;
		char* end = fields[6] + strcspn(fields[6], "\r\n");
		*end = '\0';
		if (fields[6][0] == '/' && exists(root_path(fields[6])))
			shell = fields[6];
		break;
	}
	fclose(passwd);
	return shell;
}


static std::string
alpine_release()
{
	FILE* file = fopen(root_path("/etc/alpine-release").c_str(), "r");
	char line[64] = "";
	if (file != NULL) {
		if (fgets(line, sizeof(line), file) == NULL)
			line[0] = '\0';
		fclose(file);
	}
	line[strcspn(line, "\r\n")] = '\0';
	return line[0] != '\0' ? std::string("Alpine ") + line : "Linux";
}


// #pragma mark - locale


/*!	True for the names that mean "no locale chosen": unset, empty, C or
	POSIX with or without a character set (C.UTF-8, C.utf8, POSIX.UTF-8).
*/
static bool
is_default_locale(const char* name)
{
	if (name == NULL || name[0] == '\0')
		return true;
	size_t length = strcspn(name, ".@");
	return (length == 1 && (name[0] == 'C' || name[0] == 'c'))
		|| (length == 5 && strncasecmp(name, "POSIX", 5) == 0);
}


/*!	The country a language is most often written with, for the language-only
	names Haiku uses for messages ("de.UTF-8"): Linux C libraries and the
	programs on them (ICU, Chromium, GTK, Qt) expect language_COUNTRY.
*/
static const char*
default_country(const std::string& language)
{
	static const char* const kCountries[][2] = {
		{ "ar", "EG" }, { "be", "BY" }, { "bg", "BG" }, { "ca", "ES" },
		{ "cs", "CZ" }, { "da", "DK" }, { "de", "DE" }, { "el", "GR" },
		{ "en", "US" }, { "eo", "XX" }, { "es", "ES" }, { "et", "EE" },
		{ "eu", "ES" }, { "fa", "IR" }, { "fi", "FI" }, { "fr", "FR" },
		{ "fur", "IT" }, { "gl", "ES" }, { "he", "IL" }, { "hi", "IN" },
		{ "hr", "HR" }, { "hu", "HU" }, { "id", "ID" }, { "it", "IT" },
		{ "ja", "JP" }, { "ko", "KR" }, { "lt", "LT" }, { "lv", "LV" },
		{ "nb", "NO" }, { "nl", "NL" }, { "pa", "IN" }, { "pl", "PL" },
		{ "pt", "PT" }, { "ro", "RO" }, { "ru", "RU" }, { "sk", "SK" },
		{ "sl", "SI" }, { "sq", "AL" }, { "sr", "RS" }, { "sv", "SE" },
		{ "th", "TH" }, { "tr", "TR" }, { "uk", "UA" }, { "vi", "VN" },
		{ "zh", "CN" },
	};
	for (size_t i = 0; i < sizeof(kCountries) / sizeof(kCountries[0]); i++) {
		if (language == kCountries[i][0])
			return kCountries[i][1];
	}
	return NULL;
}


/*!	A Haiku locale name as Linux C libraries name it: "de.UTF-8" ->
	"de_DE.UTF-8", "en_GB.UTF-8@strings=messages" -> "en_GB.UTF-8" (the
	modifier is Haiku's own), "pt-BR" -> "pt_BR.UTF-8", "zh_Hant_TW" ->
	"zh_TW.UTF-8", "zh_Hans" -> "zh_CN.UTF-8"; C, POSIX and C.UTF-8 ->
	"en_US.UTF-8", Haiku's default language. Never returns C.UTF-8: with it
	Linux programs found no language to translate to ("Translation:
	Unsupported language 'C.UTF-8'" on hardware).
*/
static std::string
linux_locale_name(const char* haikuName)
{
	if (is_default_locale(haikuName))
		return "en_US.UTF-8";

	std::string name(haikuName, strcspn(haikuName, ".@"));
	for (size_t i = 0; i < name.size(); i++) {
		if (name[i] == '-')
			name[i] = '_';
	}

	// language[_Script][_COUNTRY]
	std::vector<std::string> parts;
	size_t start = 0;
	while (start <= name.size()) {
		size_t end = name.find('_', start);
		if (end == std::string::npos)
			end = name.size();
		parts.push_back(name.substr(start, end - start));
		start = end + 1;
	}
	std::string language = parts[0];
	for (size_t i = 0; i < language.size(); i++)
		language[i] = tolower(language[i]);
	if (language.empty() || language.size() > 3
		|| strspn(language.c_str(), "abcdefghijklmnopqrstuvwxyz")
			!= language.size())
		return "en_US.UTF-8";

	std::string country;
	std::string script;
	for (size_t i = 1; i < parts.size(); i++) {
		const std::string& part = parts[i];
		if (part.size() == 4)
			script = part;
		else if (part.size() == 2 || part.size() == 3)
			country = part;
	}
	for (size_t i = 0; i < country.size(); i++)
		country[i] = toupper(country[i]);
	if (country.empty() && language == "zh")
		country = strcasecmp(script.c_str(), "Hant") == 0 ? "TW" : "CN";
	if (country.empty() && language == "sr" && strcasecmp(script.c_str(),
			"Latn") == 0)
		return "sr_RS.UTF-8@latin";
	if (country.empty()) {
		const char* fallback = default_country(language);
		if (fallback != NULL && strcmp(fallback, "XX") != 0)
			country = fallback;
	}
	if (country.empty())
		return language + ".UTF-8";
	return language + "_" + country + ".UTF-8";
}


//!	The first of \a names (environment variables) that names a locale.
static const char*
chosen_locale(const char* const* names)
{
	for (int i = 0; names[i] != NULL; i++) {
		const char* value = getenv(names[i]);
		if (!is_default_locale(value))
			return value;
	}
	return NULL;
}


/*!	LANG, LANGUAGE and the formatting categories for the Linux side.
	Messages: LC_ALL, LC_MESSAGES or LANG from Haiku's environment when one
	names a real locale (Terminal's profile sets LC_MESSAGES from the Locale
	preferences), otherwise the Locale preferences' first language.
	LANGUAGE lists all preferred languages (gettext's fallback list).
	Formatting (numbers, dates, money, units, paper): LC_ALL, the category
	itself, LC_NUMERIC, or the Locale preferences' formatting conventions;
	set only where it differs from LANG.
*/
static void
linux_locale_environment(std::vector<std::string>& environment)
{
	BMessage preferred;
	BLocaleRoster::Default()->GetPreferredLanguages(&preferred);

	static const char* const kMessages[]
		= { "LC_ALL", "LC_MESSAGES", "LANG", NULL };
	const char* messages = chosen_locale(kMessages);
	std::string lang;
	if (messages != NULL)
		lang = linux_locale_name(messages);
	else {
		const char* first = NULL;
		if (preferred.FindString("language", &first) != B_OK)
			first = "en";
		lang = linux_locale_name(first);
	}
	environment.push_back("LANG=" + lang);

	std::string languages;
	const char* language;
	for (int32 i = 0; preferred.FindString("language", i, &language) == B_OK;
			i++) {
		std::string entry = linux_locale_name(language);
		entry = entry.substr(0, entry.find('.'));
		if (!languages.empty())
			languages += ":";
		languages += entry;
	}
	if (languages.empty())
		languages = lang.substr(0, lang.find('.'));
	environment.push_back("LANGUAGE=" + languages);

	std::string formatting;
	BFormattingConventions conventions;
	if (BLocale::Default()->GetFormattingConventions(&conventions) == B_OK
		&& conventions.LanguageCode() != NULL) {
		std::string id = conventions.LanguageCode();
		if (conventions.CountryCode() != NULL)
			id += std::string("_") + conventions.CountryCode();
		formatting = linux_locale_name(id.c_str());
	}

	static const char* const kCategories[] = { "LC_NUMERIC", "LC_TIME",
		"LC_MONETARY", "LC_MEASUREMENT", "LC_PAPER", NULL };
	for (int i = 0; kCategories[i] != NULL; i++) {
		const char* names[] = { "LC_ALL", kCategories[i], "LC_NUMERIC",
			NULL };
		const char* value = chosen_locale(names);
		std::string category = value != NULL ? linux_locale_name(value)
			: formatting;
		if (!category.empty() && category != lang)
			environment.push_back(std::string(kCategories[i]) + "=" + category);
	}
}


// #pragma mark -


/*!	Batch 18 (R12): whether X11 programs have Xwayland: the package is
	installed, and neither the compositor ("disabled") nor "xwayland" is
	switched off in ~/config/settings/Renga/wayland (on by default since
	R12b)
*/
static bool
xwayland_available()
{
	if (access("/boot/system/bin/Xwayland", X_OK) != 0)
		return false;
	BPath path;
	if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) != B_OK
		|| path.Append("Renga/wayland") != B_OK) {
		return true;
	}
	void* handle = load_driver_settings(path.Path());
	if (handle == NULL)
		return true;
	bool available = !get_driver_boolean_parameter(handle, "disabled", false,
			true)
		&& get_driver_boolean_parameter(handle, "xwayland", true, true);
	unload_driver_settings(handle);
	return available;
}


static std::vector<std::string>
linux_environment(const std::string& shell)
{
	std::vector<std::string> environment;
	const char* home = getenv("HOME");
	const char* term = getenv("TERM");
	const char* user = getenv("USER");
	if (user == NULL) {
		struct passwd* entry = getpwuid(getuid());
		user = entry != NULL ? entry->pw_name : "user";
	}
	environment.push_back(std::string("PATH=") + kLinuxPath);
	environment.push_back(std::string("HOME=")
		+ (home != NULL ? home : "/boot/home"));
	environment.push_back(std::string("TERM=")
		+ (term != NULL ? term : "xterm-256color"));
	linux_locale_environment(environment);
	environment.push_back(std::string("USER=") + user);
	environment.push_back(std::string("LOGNAME=") + user);
	// fix/xdg-runtime-private: the user's own runtime directory,
	// /boot/system/var/run/user/<uid>, 0700 (RuntimeDirectory.h), made if
	// missing; not the shared /tmp. One that is a link or someone else's is
	// refused by the servers, which then do not listen there.
	char runtime[B_PATH_NAME_LENGTH];
	char reason[128] = "";
	if (make_runtime_directory(runtime, sizeof(runtime), reason,
			sizeof(reason)) != B_OK) {
		fprintf(stderr, "linux: the runtime directory %s is refused (%s); "
			"the session bus and Wayland are not there\n", runtime, reason);
	}
	environment.push_back(std::string("XDG_RUNTIME_DIR=") + runtime);
	environment.push_back("WAYLAND_DISPLAY=wayland-0");
	// batch 18 (R12): X11 programs through Xwayland (the compositor starts
	// it on demand), as SetupEnvironment says for native programs
	if (xwayland_available()) {
		environment.push_back(std::string("DISPLAY=") + runtime + "/X0");
		environment.push_back(std::string("XAUTHORITY=") + runtime
			+ "/Xauthority");
	}
	// Renga's session bus (session_bus): notifications, UPower, portals,
	// Secret Service
	environment.push_back(std::string("DBUS_SESSION_BUS_ADDRESS=unix:path=")
		+ runtime + "/bus");
	// batch 12: and as the system bus. Renga has no other, and UPower, a
	// system service on Linux, is on this one; without it programs looked
	// for /run/dbus/system_bus_socket (Chromium logged it missing)
	environment.push_back(std::string("DBUS_SYSTEM_BUS_ADDRESS=unix:path=")
		+ runtime + "/bus");
	// batch 19 (R10 part 1, relay M-21): sound through pulse_server, the
	// PulseAudio-protocol server on the Media Kit. Named whether or not
	// the switch "linux_audio" is on: libpulse then neither looks for
	// other servers nor autospawns a daemon in the Linux root, and a
	// server that is off, missing or crashed refuses the connection at
	// once, so the program plays nothing rather than waiting.
	environment.push_back(std::string("PULSE_SERVER=unix:") + runtime
		+ "/pulse/native");
	environment.push_back("SHELL=" + shell);
	// batch 11: HiDPI from Renga's font size (linux-apps theme writes the
	// scale); what the user set in the environment wins
	FILE* scaleFile = fopen((std::string(home != NULL ? home : "/boot/home")
		+ "/.config/renguin/scale").c_str(), "r");
	float scale = 1.0f;
	if (scaleFile != NULL) {
		if (fscanf(scaleFile, "%f", &scale) != 1)
			scale = 1.0f;
		fclose(scaleFile);
	}
	if (scale >= 1.25f && scale <= 4.0f) {
		int whole = scale >= 1.75f ? (int)(scale + 0.25f) : 1;
		char value[32];
		if (getenv("GDK_SCALE") == NULL) {
			snprintf(value, sizeof(value), "GDK_SCALE=%d", whole);
			environment.push_back(value);
			snprintf(value, sizeof(value), "GDK_DPI_SCALE=%.3f",
				scale / whole);
			environment.push_back(value);
		}
		if (getenv("QT_SCALE_FACTOR") == NULL) {
			snprintf(value, sizeof(value), "QT_SCALE_FACTOR=%.2f", scale);
			environment.push_back(value);
		}
	}
	// Qt's colours from Renga's appearance (linux-apps theme) need the
	// qt6ct or qt5ct platform theme; used when the root has one of them
	if (exists(root_path("/usr/lib/qt6/plugins/platformthemes/libqt6ct.so")))
		environment.push_back("QT_QPA_PLATFORMTHEME=qt6ct");
	else if (exists(root_path(
			"/usr/lib/qt5/plugins/platformthemes/libqt5ct.so"))) {
		environment.push_back("QT_QPA_PLATFORMTHEME=qt5ct");
	}
	return environment;
}


/*!	Brings the GTK and Qt colours up to date with Renga's appearance
	(linux-apps theme, F-27 "Matching look"), in the background: it needs
	app_server and must not delay the program.
*/
static void
update_theme()
{
	// only when Renga's appearance or the Renguin settings changed since
	// the files were written
	const char* home = getenv("HOME") != NULL ? getenv("HOME") : "/boot/home";
	std::string written = std::string(home) + "/.config/gtk-3.0/settings.ini";
	std::string appearance = std::string(home)
		+ "/config/settings/system/app_server/appearance";
	std::string settings = std::string(home)
		+ "/config/settings/Renguin/settings";
	// batch 11: the font size sets the HiDPI scale
	std::string fonts = std::string(home)
		+ "/config/settings/system/app_server/fonts";
	struct stat writtenStat, other;
	if (stat(written.c_str(), &writtenStat) == 0
		&& (stat(fonts.c_str(), &other) != 0
			|| other.st_mtime <= writtenStat.st_mtime)
		&& (stat(appearance.c_str(), &other) != 0
			|| other.st_mtime <= writtenStat.st_mtime)
		&& (stat(settings.c_str(), &other) != 0
			|| other.st_mtime <= writtenStat.st_mtime)) {
		return;
	}

	// twice forked: the Linux program this process becomes must not get a
	// child it does not know about (wait() would report it)
	pid_t child = fork();
	if (child < 0)
		return;
	if (child > 0) {
		waitpid(child, NULL, 0);
		return;
	}
	if (fork() != 0)
		_exit(0);
	int null = open("/dev/null", O_RDWR);
	if (null >= 0) {
		dup2(null, 1);
		dup2(null, 2);
	}
	execl("/bin/linux-apps", "linux-apps", "theme", (char*)NULL);
	_exit(127);
}


/*!	Batch 11: Linux programs run as a normal user ("user", uid and gid
	1000, home /boot/home); Renguin shows Renga's uid 0 as 1000 to them
	(switch "linux_user"). The root's passwd and group files get that user,
	and a "sudo" that runs a command as root (RENGUIN_ROOT=1), which apk
	needs; "linux --root" starts the shell or a command as root.
*/
static void
ensure_linux_user()
{
	const char* home = getenv("HOME") != NULL ? getenv("HOME") : "/boot/home";
	struct {
		const char* file;
		std::string line;
	} entries[] = {
		{ "/etc/passwd", std::string("user:x:1000:1000:Renga user:") + home
			+ ":/bin/sh\n" },
		{ "/etc/group", "user:x:1000:\n" },
	};
	for (size_t i = 0; i < sizeof(entries) / sizeof(entries[0]); i++) {
		std::string path = root_path(entries[i].file);
		FILE* file = fopen(path.c_str(), "r");
		if (file == NULL)
			continue;
		bool found = false;
		char line[512];
		while (fgets(line, sizeof(line), file) != NULL) {
			if (strncmp(line, "user:", 5) == 0)
				found = true;
		}
		fclose(file);
		if (found)
			continue;
		file = fopen(path.c_str(), "a");
		if (file != NULL) {
			fputs(entries[i].line.c_str(), file);
			fclose(file);
		}
	}
	std::string sudo = root_path("/usr/local/bin/sudo");
	if (!exists(sudo) && !exists(root_path("/usr/bin/sudo"))) {
		mkdir(root_path("/usr/local/bin").c_str(), 0755);
		FILE* file = fopen(sudo.c_str(), "w");
		if (file != NULL) {
			fputs("#!/bin/sh\n"
				"# Written by Renga's \"linux\" command: runs a command as root\n"
				"# under Renguin (Linux programs otherwise run as \"user\").\n"
				"while [ \"${1#-}\" != \"$1\" ]; do shift; done\n"
				"export RENGUIN_ROOT=1\n"
				"exec \"$@\"\n", file);
			fclose(file);
			chmod(sudo.c_str(), 0755);
		}
	}
}


/*!	Batch 11: Chromium under Renguin. Renguin has no sandbox support yet,
	and Chromium's zygote and separate GPU process do not start (the
	zygote's child never answers, the GPU process launch fails with 1002;
	F-27), so Alpine's Chromium launcher gets --no-sandbox --no-zygote
	--in-process-gpu --disable-gpu --ozone-platform=wayland through
	/etc/chromium/renguin.conf (its launcher reads every .conf there),
	which also says why, once, in the terminal. Switch "chromium_flags"
	(on).

	Batch 12: the file is written whenever the Linux root exists, not only
	once /usr/lib/chromium does: otherwise "apk add chromium" followed by
	"chromium" in the same Linux shell started Chromium without the flags,
	and it died in its sandbox (credentials.cc: Function not implemented).
	Nothing but Chromium's launcher reads /etc/chromium. The file is
	replaced by a rename, and only when its text changes, so a launcher
	sourcing it at the same moment never sees it half written.

	Batch 13: the network service runs inside the browser process
	(--enable-features=NetworkServiceInProcess). In the batch 13 harness
	run of chrome.window_multi (20261127-080322) the browser stayed up but
	logged "Network service crashed or was terminated, restarting service"
	about 40 s in, and the page's script had not run after 90 s: under one
	emulated CPU a child that does not connect within Chromium's 15 s
	launch timeout is killed (batch 10's finding for renderers), and the
	navigation waits for the network service. One process fewer to launch
	and connect. Batch 14, QEMU with KVM: chrome.window_multi passes with
	and without it (20261127-143228, -143623), so the cloud failure was the
	slow emulation; kept for slow machines. Caveat: Chromium takes only the
	last --enable-features on its command line, so one passed in "$@"
	replaces this one.

	Batch 16: Chromium's own process model. Renguin now passes the
	sender's credentials on AF_UNIX sockets (SO_PASSCRED; the zygote's
	children ping the browser with them), has capget()/capset() (each
	zygote child drops its capabilities) and the link count of
	/proc/<pid>/task (the GPU process CHECKs it), so --no-zygote,
	--in-process-gpu and the in-process network service are gone: the
	zygote, renderers, the GPU process and the network service run as on
	Linux (review of PR 63: Debian roots get the same file as
	/etc/chromium.d/renguin, which Debian's launcher sources, and
	--disable-gpu only while there is no /dev/dri/renderD128).
	What stays: --no-sandbox, since the sandbox needs user, PID and
	network namespaces and seccomp-bpf with SIGSYS (coordinator,
	2026-11-28: off by default, said plainly in the note and in the
	Renguin Manager; a separate item); --disable-gpu, since a Linux root
	has no GL driver for Renga's GPUs (no DRM render node; Alpine's EGL
	cannot load its gallium driver), so the GPU process exits during GL
	initialisation and the window never gets a frame (run
	20261128-174931); with it the GPU process composites in software, as
	--in-process-gpu did in the browser; and --ozone-platform=wayland.
	The note's marker file is new, so users who saw the old note see this
	one once.

	Batch 17 (R6): --no-sandbox is gone. Renguin now has what Chromium's
	sandbox needs (user, PID and network namespaces, clone(CLONE_FS) and
	chroot() to /proc/self/fdinfo/, seccomp-bpf with SIGSYS and TSYNC), so
	the zygote and its children run under both of its layers
	(docs/design/renguin-security-model.md, section 9). The switch
	"chromium_no_sandbox" (off by default; Renguin Manager, with a warning)
	puts --no-sandbox back for troubleshooting, with the note above once.
	Without a render node the GPU process also gets --disable-gpu-sandbox:
	Alpine's Chromium 158 with musl 1.2.6 loses its software-compositing
	GPU process to its own seccomp policy, on Linux too (checked on a Linux
	host's Wayland: "seccomp-bpf failure in syscall nr=0x148" three times,
	then "GPU process isn't usable"). Its shared memory region's reopen
	through /proc/self/fd is refused by the GPU broker, the /dev/shm
	fallback's fallocate() by the policy, and the next fallback's pwrite()
	is musl's pwritev2(RWF_NOAPPEND), which the policy traps. The renderers,
	the network service and the other children keep both layers.
*/
static const char* kChromiumConfHead =
	"# Written by Renga's \"linux\" command (switch \"chromium_flags\" in the\n"
	"# Renguin Manager).\n";
// batch 17 (R6): Chromium's own sandbox is on: Renguin has the user, PID
// and network namespaces and seccomp-bpf it needs
static const char* kChromiumConfSandbox =
	"# Chromium runs with its sandbox (namespaces and seccomp-bpf). The\n"
	"# switch \"chromium_no_sandbox\" turns it off, for troubleshooting.\n";
// the switch "chromium_no_sandbox" (off by default): --no-sandbox, said
// once in the terminal
static const char* kChromiumConfNoSandbox =
	"# The switch \"chromium_no_sandbox\" is on: web content runs without\n"
	"# Chromium's sandbox.\n"
	"if [ ! -e \"$HOME/.config/renguin/chromium-sandbox-noted\" ]; then\n"
	"	echo \"Renguin: Chromium runs with --no-sandbox: web content runs "
		"without Chromium's sandbox (switch \\\"chromium_no_sandbox\\\" "
		"in the Renguin Manager).\" >&2\n"
	"	mkdir -p \"$HOME/.config/renguin\" && : > "
		"\"$HOME/.config/renguin/chromium-sandbox-noted\"\n"
	"fi\n"
	"CHROMIUM_FLAGS=\"$CHROMIUM_FLAGS --no-sandbox\"\n";
static const char* kChromiumConfTail =
	"CHROMIUM_FLAGS=\"$CHROMIUM_FLAGS --ozone-platform=wayland\"\n"
	"# No GL driver reaches Renga's GPUs without a DRM render node: software\n"
	"# compositing then (the GPU process would fail and leave no frame).\n"
	"# The GPU process's own seccomp policy is off then: its software\n"
	"# output's shared memory falls back to pwrite(), which musl makes\n"
	"# pwritev2() and the policy traps (the same on Linux); web content\n"
	"# keeps its sandbox.\n"
	"[ -e /dev/dri/renderD128 ] || CHROMIUM_FLAGS=\"$CHROMIUM_FLAGS "
		"--disable-gpu --disable-gpu-sandbox\"\n";


static bool
linux_setting(const char* name, bool fallback)
{
	const char* home = getenv("HOME") != NULL ? getenv("HOME") : "/boot/home";
	FILE* file = fopen((std::string(home)
		+ "/config/settings/Renguin/settings").c_str(), "r");
	if (file == NULL)
		return fallback;
	bool value = fallback;
	char line[256];
	size_t length = strlen(name);
	while (fgets(line, sizeof(line), file) != NULL) {
		if (strncmp(line, name, length) == 0 && line[length] == ' ')
			value = strncmp(line + length + 1, "false", 5) != 0;
	}
	fclose(file);
	return value;
}


/*!	Writes \a text to the Linux root's \a linuxPath with \a mode, only when
	the file's text differs, through a temporary file and rename(), so a
	program reading it at the same moment never sees it half written.
*/
static void
write_file_in_root(const std::string& root, const char* linuxPath,
	const char* text, mode_t mode)
{
	std::string path = root + linuxPath;
	FILE* file = fopen(path.c_str(), "r");
	if (file != NULL) {
		// (batch 14: the whole file; the bwrap shim is larger than 4 KB)
		std::string current;
		char buffer[4096];
		size_t length;
		while ((length = fread(buffer, 1, sizeof(buffer), file)) > 0)
			current.append(buffer, length);
		fclose(file);
		if (current == text)
			return;
	}
	// the parent directories (/etc/apk/commit_hooks.d, /etc/chromium)
	std::string linuxFile(linuxPath);
	for (size_t slash = linuxFile.find('/', 1); slash != std::string::npos;
			slash = linuxFile.find('/', slash + 1))
		mkdir((root + linuxFile.substr(0, slash)).c_str(), 0755);
	char temporary[PATH_MAX];
	snprintf(temporary, sizeof(temporary), "%s.%ld", path.c_str(),
		(long)getpid());
	file = fopen(temporary, "w");
	if (file == NULL)
		return;
	bool written = fputs(text, file) >= 0;
	written = fclose(file) == 0 && written;
	chmod(temporary, mode);
	if (!written || rename(temporary, path.c_str()) != 0)
		unlink(temporary);
}


static void
write_root_file(const char* linuxPath, const char* text, mode_t mode)
{
	write_file_in_root(kRoot, linuxPath, text, mode);
}


/*!	Batch 16 (review of PR 63): the other Linux roots
	(/boot/system/non-packaged/compat/linux-roots/<name>, the Debian root
	of batch 14) whose Chromium launcher is Debian's: it sources every file
	in /etc/chromium.d, with the same CHROMIUM_FLAGS variable.
*/
static std::vector<std::string>
debian_roots()
{
	std::vector<std::string> roots;
	std::string parent(kRoot);
	parent = parent.substr(0, parent.rfind('/')) + "/linux-roots";
	DIR* directory = opendir(parent.c_str());
	if (directory == NULL)
		return roots;
	while (dirent* entry = readdir(directory)) {
		if (entry->d_name[0] == '.')
			continue;
		std::string root = parent + "/" + entry->d_name;
		if (exists(root + "/etc/debian_version"))
			roots.push_back(root);
	}
	closedir(directory);
	return roots;
}


static void
ensure_chromium_flags()
{
	std::vector<std::string> debian = debian_roots();
	if (!linux_setting("chromium_flags", true)) {
		unlink(root_path("/etc/chromium/renguin.conf").c_str());
		for (size_t i = 0; i < debian.size(); i++)
			unlink((debian[i] + "/etc/chromium.d/renguin").c_str());
		return;
	}
	// batch 17 (R6): the sandbox stays on unless the switch
	// "chromium_no_sandbox" (off by default) asks for --no-sandbox
	std::string conf = std::string(kChromiumConfHead)
		+ (linux_setting("chromium_no_sandbox", false)
			? kChromiumConfNoSandbox : kChromiumConfSandbox)
		+ kChromiumConfTail;
	write_root_file("/etc/chromium/renguin.conf", conf.c_str(), 0644);
	for (size_t i = 0; i < debian.size(); i++) {
		write_file_in_root(debian[i], "/etc/chromium.d/renguin",
			conf.c_str(), 0644);
	}
}


/*!	Batch 12 (hardware report): Linux programs installed with apk appeared
	in Deskbar's Applications only after the next login or a Renguin
	Manager refresh. apk runs the scripts in /etc/apk/commit_hooks.d after
	each change ("pre-commit", then "post-commit"); this one runs Haiku's
	linux-apps sync (Renguin finds /boot/system/bin in Haiku's own root),
	which updates the Deskbar entries from the .desktop files. Switch
	"apk_sync" (on).
*/
static const char* kApkHook =
	"#!/bin/sh\n"
	"# Written by Renga's \"linux\" command (switch \"apk_sync\" in the\n"
	"# Renguin Manager): after apk adds or removes programs, Deskbar's\n"
	"# Applications are brought up to date.\n"
	"[ \"$1\" = post-commit ] || exit 0\n"
	"[ -x /boot/system/bin/linux-apps ] || exit 0\n"
	"/boot/system/bin/linux-apps sync > /dev/null 2>&1 < /dev/null\n"
	"exit 0\n";
static const char* kApkHookPath = "/etc/apk/commit_hooks.d/renga-apps.hook";


static void
ensure_apk_hook()
{
	if (!linux_setting("apk_sync", true)) {
		unlink(root_path(kApkHookPath).c_str());
		return;
	}
	if (exists(root_path("/etc/apk")))
		write_root_file(kApkHookPath, kApkHook, 0755);
}


/*!	Batch 19 (R10 part 1): libpulse in the Linux root must never start a
	PulseAudio daemon of its own (there is none to start, and trying costs
	time): PULSE_SERVER (linux_environment()) already rules it out, and
	this client configuration says so for programs that clear their
	environment. Only where libpulse's configuration directory exists.
*/
static void
ensure_pulse_client_conf()
{
	if (!exists(root_path("/etc/pulse")))
		return;
	write_root_file("/etc/pulse/client.conf.d/50-renga.conf",
		"# Written by Renga's \"linux\" command: sound goes to Renga's\n"
		"# pulse_server (PULSE_SERVER); never start a daemon here.\n"
		"autospawn = no\n", 0644);
}


/*!	Batch 14: Linux programs share Haiku's /tmp. The root is set up without
	/tmp and /var/tmp (setup(), build-root.sh), so a Linux program's /tmp
	path falls through to Haiku's /tmp. Once something creates a /tmp
	directory inside the root (a package's install script, a program that
	makes its own temporary directory tree), every Linux program's /tmp
	files land in that directory instead, invisible to Haiku programs: the
	AppImage runtime's and the Open with launcher's files in the harness
	(linux_apps.appimage and linux_apps.open_with failed in every full
	renga-raw run since batch 11, and passed alone). Here, at each start of
	a Linux program through this command, such a directory becomes a link
	to Haiku's /tmp (a link target under /boot/system/ is a host path to
	Renguin); one with files in it is kept, renamed, so nothing is lost.
*/
static void
ensure_shared_tmp()
{
	static const char* const kShared[] = { "/tmp", "/var/tmp" };
	for (size_t i = 0; i < sizeof(kShared) / sizeof(kShared[0]); i++) {
		std::string path = root_path(kShared[i]);
		struct stat st;
		if (lstat(path.c_str(), &st) != 0 || S_ISLNK(st.st_mode))
			continue;
		if (S_ISDIR(st.st_mode) && rmdir(path.c_str()) != 0) {
			// not empty: keep its files aside
			char aside[PATH_MAX];
			snprintf(aside, sizeof(aside), "%s.renga-%ld", path.c_str(),
				(long)time(NULL));
			if (rename(path.c_str(), aside) != 0)
				continue;
		} else if (!S_ISDIR(st.st_mode))
			continue;
		symlink("/boot/system/cache/tmp", path.c_str());
	}
}


/*!	Batch 14 (maintainer, 2026-11-27: Flatpak step 1, unsandboxed; design
	docs/design/flatpak-and-steam-under-renguin.md). Switch "flatpak" in
	the Renguin Manager, off by default. Flatpak runs every program through
	bubblewrap, which needs namespaces Renguin does not have; Renga's own
	bwrap (kBwrapShim) lays the mounts out as links in a private directory
	and chroot()s into it (Renguin's chroot, batch 14): no sandbox, and it
	says so. It is kept in /usr/local/lib/renguin/bwrap and copied to
	/usr/bin/bwrap, where Flatpak looks for it; Alpine's bubblewrap, which
	"apk add flatpak" brings, is moved aside to /usr/bin/bwrap.alpine. An
	apk commit hook puts the shim back after apk changes. Off: the shim
	and the hook go, Alpine's bwrap comes back.
	R5 (batch 17): Renguin now has the namespaces bubblewrap needs (user,
	mount, PID, network with loopback per namespace, IPC, UTS, cgroup;
	seccomp), so Flatpak's programs run sandboxed by Alpine's own bwrap.
	Setting "flatpak_sandbox" (on by default) keeps Alpine's bwrap at
	/usr/bin/bwrap; off, the shim is used as before (no sandbox), for a
	program the sandbox breaks.
*/
static const char* kBwrapShim = R"shim(#!/bin/sh
# bwrap for Renguin (written by Renga's "linux" command, switch "flatpak"
# in the Renguin Manager). Renguin has no namespaces yet, so this is not a
# sandbox: it lays out the mounts Flatpak asks for as symbolic links in a
# private directory and chroot()s into it (Renguin's chroot, batch 14).
# Binds become links to host paths (Renguin follows targets under
# /boot/system/ and /boot/home/ on the host); namespace, seccomp and
# capability options are accepted and ignored.
LINUX_ROOT=${RENGUIN_BWRAP_LINUX_ROOT-/boot/system/non-packaged/compat/linux}
# Haiku's /tmp: the Linux root has no /tmp or /var/tmp of its own
SHARED_TMP=${RENGUIN_BWRAP_SHARED_TMP-/boot/system/cache/tmp}
root=$(mktemp -d /tmp/renguin-bwrap.XXXXXX) || exit 1
chdir=/
clearenv=0
envfile=$root.env
: > "$envfile"
[ -n "$RENGUIN_BWRAP_QUIET" ] || echo "bwrap (Renguin): no sandbox; \
Flatpak programs run with your rights." >&2

host() {
	case "$1" in
		/boot/*) printf '%s' "$1" ;;
		/tmp|/tmp/*) printf '%s%s' "$SHARED_TMP" "${1#/tmp}" ;;
		/var/tmp|/var/tmp/*) printf '%s%s' "$SHARED_TMP" "${1#/var/tmp}" ;;
		/*) printf '%s%s' "$LINUX_ROOT" "$1" ;;
		*) printf '%s/%s' "$(pwd)" "$1" ;;
	esac
}

# inside <destination>: whether nothing on the way to it in the new root is
# a link. A bind's link leads out of the private directory (into the
# Linux root, an installed runtime, the user's files): nothing may be
# created, removed or written through it, so an option for a place inside
# another bind is skipped (Renguin has no mount namespace to put it there).
inside() {
	case "$1" in /*) ;; *) return 1 ;; esac
	# no "." or ".." components: they would walk back out of a bind's place
	case "/$1/" in */./*|*/../*) return 1 ;; esac
	insidePath=$root
	insideRest=${1#/}
	while :; do
		case "$insideRest" in
			*/*) insidePath=$insidePath/${insideRest%%/*}
				insideRest=${insideRest#*/} ;;
			*) break ;;
		esac
		[ -L "$insidePath" ] && return 1
	done
	return 0
}

skipped() {
	echo "bwrap (Renguin): $1 is inside another bind; skipped" >&2
}

# host_side <destination>: whether it is under /boot. The new root never
# has a /boot, so Renguin resolves such paths in Haiku's own tree, where
# they already are (Flatpak binds the home and its own directories at
# their own paths); a directory made for them here would hide Haiku's.
host_side() {
	case "$1" in /boot|/boot/*) return 0 ;; esac
	return 1
}

place() {
	# $1 host target, $2 destination inside the new root
	if [ "$2" = / ]; then
		# a whole tree at the root (Flatpak's install triggers use
		# --ro-bind / /): a link for each of its entries, except the ones
		# Renguin answers itself or that are shared with Haiku
		for entry in "${1%/}"/* "${1%/}"/.[!.]*; do
			[ -e "$entry" ] || [ -L "$entry" ] || continue
			name=${entry##*/}
			case "$name" in ""|.|..|proc|dev|tmp) continue ;; esac
			rm -rf "${root:?}/$name" 2>/dev/null
			ln -s "$entry" "${root:?}/$name"
		done
		return
	fi
	if host_side "$2"; then
		[ "$1" = "$2" ] || echo "bwrap (Renguin): $2 is Haiku's own" \
			"path; $1 not bound there" >&2
		return
	fi
	inside "$2" || { skipped "$2"; return; }
	mkdir -p "$root$(dirname "$2")"
	rm -rf "${root:?}$2" 2>/dev/null
	ln -s "$1" "$root$2"
}

quote() {
	printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")"
}

# --args <fd>: more arguments, NUL-separated, read first
expanded=""
while [ $# -gt 0 ]; do
	if [ "$1" = "--args" ]; then
		list=$root.args
		eval "tr '\\000' '\\n' <&$2" > "$list"
		while IFS= read -r line; do
			expanded="$expanded $(quote "$line")"
		done < "$list"
		shift 2
		continue
	fi
	expanded="$expanded $(quote "$1")"
	shift
done
eval "set -- $expanded"

while [ $# -gt 0 ]; do
	case "$1" in
		--) shift; break ;;
		--bind|--ro-bind|--dev-bind|--bind-try|--ro-bind-try|--dev-bind-try)
			case "$2" in
				/dev|/dev/*|/proc|/proc/*) ;;
				*) [ -e "$2" ] || case "$1" in *-try) shift 3; continue ;; esac
				   place "$(host "$2")" "$3" ;;
			esac
			shift 3 ;;
		--symlink)
			if host_side "$3"; then
				echo "bwrap (Renguin): $3 is Haiku's own path; no link" >&2
			elif inside "$3" && [ "$3" != / ]; then
				mkdir -p "$root$(dirname "$3")"
				rm -rf "${root:?}$3" 2>/dev/null
				ln -s "$2" "$root$3"
			else
				skipped "$3"
			fi
			shift 3 ;;
		--setenv)
			printf 'export %s=%s\n' "$2" "$(quote "$3")" >> "$envfile"
			shift 3 ;;
		--unsetenv)
			printf 'unset %s\n' "$2" >> "$envfile"
			shift 2 ;;
		--clearenv) clearenv=1; shift ;;
		--chdir) chdir=$2; shift 2 ;;
		--dir|--tmpfs|--mqueue)
			if [ "$2" = / ] || host_side "$2"; then
				:
			elif inside "$2"; then
				[ -d "$root$2" ] && [ ! -L "$root$2" ] \
					|| rm -rf "${root:?}$2" 2>/dev/null
				mkdir -p "$root$2"
			else
				skipped "$2"
			fi
			shift 2 ;;
		--proc|--dev) shift 2 ;;
		--file|--bind-data|--ro-bind-data)
			if host_side "$3"; then
				echo "bwrap (Renguin): $3 is Haiku's own path; not written" >&2
			elif inside "$3" && [ "$3" != / ]; then
				mkdir -p "$root$(dirname "$3")"
				rm -rf "${root:?}$3" 2>/dev/null
				eval "cat <&$2" > "$root$3"
			else
				skipped "$3"
			fi
			shift 3 ;;
		--chmod)
			! host_side "$3" && inside "$3" && [ ! -L "$root$3" ] \
				&& chmod "$2" "$root$3" 2>/dev/null
			shift 3 ;;
		--bind-fd|--ro-bind-fd)
			# Flatpak 1.16 binds the runtime (/usr), the application (/app)
			# and its data directories by descriptor: Renguin's
			# /proc/self/fd names a directory descriptor. busybox is
			# started as a program: ash's in-process readlink, in the
			# forked subshell of $(...), gets ENOENT under Renguin.
			source=$(busybox readlink "/proc/self/fd/$2" 2>/dev/null \
				|| readlink "/proc/self/fd/$2" 2>/dev/null)
			case "$source" in
				/*) place "$(host "$source")" "$3" ;;
				*) echo "bwrap (Renguin): $1 $2: no path for the" \
					"descriptor; $3 skipped" >&2 ;;
			esac
			shift 3 ;;
		--info-fd|--json-status-fd)
			eval "printf '{ \"child-pid\": %d }\\n' $$ >&$2"
			eval "exec $2>&-"
			shift 2 ;;
		--block-fd|--userns-block-fd)
			eval "head -c 1 <&$2" > /dev/null
			shift 2 ;;
		--seccomp|--add-seccomp-fd|--sync-fd|--userns|--userns2|--pidns|\
		--exec-label|--file-label|--uid|--gid|--hostname|--lock-file|\
		--cap-add|--cap-drop|--perms|--size|--remount-ro|--argv0)
			shift 2 ;;
		--*) shift ;;
		*) break ;;
	esac
done

[ $# -gt 0 ] || { echo "bwrap (Renguin): no command" >&2; exit 1; }
for directory in /tmp /run /var/tmp; do
	[ -e "$root$directory" ] || mkdir -p "$root$directory"
done
envtext=$(cat "$envfile")
if [ -n "$RENGUIN_BWRAP_DRY_RUN" ]; then
	# for the tests: the layout, the environment and the command
	(cd "$root" && find . | sort | while read -r entry; do
		if [ -L "$entry" ]; then
			echo "$entry -> $(readlink "$entry")"
		else
			echo "$entry"
		fi
	done)
	echo "env: $envtext"
	echo "chdir: $chdir"
	echo "command: $*"
	rm -rf "${root:?}" "$envfile" "$root.args"
	exit 0
fi
rm -f "$envfile" "$root.args"
if [ $clearenv = 1 ]; then
	exec env -i RENGUIN_BWRAP_ENV="$envtext" RENGUIN_BWRAP_CHDIR="$chdir" \
		chroot "$root" /bin/sh -c 'eval "$RENGUIN_BWRAP_ENV"; unset \
RENGUIN_BWRAP_ENV; cd "$RENGUIN_BWRAP_CHDIR" 2>/dev/null; \
unset RENGUIN_BWRAP_CHDIR; exec "$@"' bwrap "$@"
fi
export RENGUIN_BWRAP_ENV="$envtext" RENGUIN_BWRAP_CHDIR="$chdir"
exec chroot "$root" /bin/sh -c 'eval "$RENGUIN_BWRAP_ENV"; unset \
RENGUIN_BWRAP_ENV; cd "$RENGUIN_BWRAP_CHDIR" 2>/dev/null; \
unset RENGUIN_BWRAP_CHDIR; exec "$@"' bwrap "$@"
)shim";
static const char* kBwrapShimMarker = "bwrap for Renguin";
static const char* kFlatpakHook =
	"#!/bin/sh\n"
	"# Written by Renga's \"linux\" command (switch \"flatpak\"): keeps\n"
	"# Renga's bwrap in place after apk changes (bubblewrap updates).\n"
	"[ \"$1\" = post-commit ] || exit 0\n"
	"[ -x /boot/system/bin/linux ] || exit 0\n"
	"/boot/system/bin/linux --ensure-flatpak > /dev/null 2>&1 < /dev/null\n"
	"exit 0\n";
static const char* kFlatpakHookPath
	= "/etc/apk/commit_hooks.d/renga-flatpak.hook";


static bool
file_contains(const std::string& path, const char* text)
{
	FILE* file = fopen(path.c_str(), "r");
	if (file == NULL)
		return false;
	std::string content;
	char buffer[4096];
	size_t length;
	while ((length = fread(buffer, 1, sizeof(buffer), file)) > 0)
		content.append(buffer, length);
	fclose(file);
	return content.find(text) != std::string::npos;
}


static void
ensure_flatpak()
{
	std::string bwrap = root_path("/usr/bin/bwrap");
	std::string alpine = root_path("/usr/bin/bwrap.alpine");
	// R5: with the sandbox (the default) Alpine's bwrap is the one, as when
	// Flatpak is off
	if (!linux_setting("flatpak", false)
		|| linux_setting("flatpak_sandbox", true)) {
		unlink(root_path(kFlatpakHookPath).c_str());
		unlink(root_path("/usr/local/lib/renguin/bwrap").c_str());
		if (file_contains(bwrap, kBwrapShimMarker)) {
			unlink(bwrap.c_str());
			if (exists(alpine))
				rename(alpine.c_str(), bwrap.c_str());
		}
		return;
	}
	write_root_file("/usr/local/lib/renguin/bwrap", kBwrapShim, 0755);
	if (exists(bwrap) && !file_contains(bwrap, kBwrapShimMarker))
		rename(bwrap.c_str(), alpine.c_str());
	write_root_file("/usr/bin/bwrap", kBwrapShim, 0755);
	if (exists(root_path("/etc/apk")))
		write_root_file(kFlatpakHookPath, kFlatpakHook, 0755);
}


static void
usage()
{
	printf("Usage: linux [<command> [<argument>...]]\n"
		"       linux --setup\n"
		"       linux --root [<command> [<argument>...]]\n"
		"Starts the Linux root's shell, or runs one Linux command, under\n"
		"Renguin with a clean Linux environment (PATH and the rest).\n"
		"--setup gets a Linux root (Alpine Linux %s) if there is none.\n"
		"Linux programs run as \"user\" (Renga's user, uid 1000 to them);\n"
		"--root runs as root (inside, \"sudo <command>\" does the same).\n",
		kAlpineRelease);
}


int
main(int argc, char** argv)
{
	if (argc > 1 && (strcmp(argv[1], "--help") == 0
			|| strcmp(argv[1], "-h") == 0)) {
		usage();
		return 0;
	}
	if (!exists(kRenguinModule)) {
		fprintf(stderr, "linux: this system cannot run Linux programs "
			"(Renguin is not installed).\n");
		return 1;
	}
	if (argc > 1 && strcmp(argv[1], "--ensure-flatpak") == 0) {
		// the apk hook and the Renguin Manager's switches (Flatpak; batch
		// 17, R6: Chromium's sandbox, so that the switch applies to the
		// next Chromium, not only after the next "linux")
		if (!root_installed())
			return 1;
		ensure_flatpak();
		ensure_chromium_flags();
		return 0;
	}
	if (argc > 1 && strcmp(argv[1], "--setup") == 0) {
		int status = setup();
		if (status != 0 || argc == 2 || strcmp(argv[2], "--shell") != 0)
			return status;
		// "--setup --shell" (the Linux shell's Deskbar entry): go on
		argc = 1;
	}
	bool asRoot = false;
	if (argc > 1 && strcmp(argv[1], "--root") == 0) {
		asRoot = true;
		argv++;
		argc--;
	}
	if (!root_installed()) {
		print_missing_root();
		return 1;
	}

	write_profile_script();
	ensure_linux_user();
	ensure_chromium_flags();
	ensure_apk_hook();
	ensure_pulse_client_conf();
	ensure_shared_tmp();
	ensure_flatpak();
	std::string shell = login_shell();
	update_theme();
	std::vector<std::string> environment = linux_environment(shell);
	if (asRoot)
		environment.push_back("RENGUIN_ROOT=1");
	std::vector<char*> envp;
	for (size_t i = 0; i < environment.size(); i++)
		envp.push_back((char*)environment[i].c_str());
	envp.push_back(NULL);

	if (argc > 1) {
		// one command, looked up with the Linux PATH by the root's sh
		std::string sh = root_path("/bin/sh");
		std::vector<char*> args;
		args.push_back((char*)"sh");
		args.push_back((char*)"-c");
		args.push_back((char*)"exec \"$@\"");
		args.push_back((char*)"sh");
		for (int i = 1; i < argc; i++)
			args.push_back(argv[i]);
		args.push_back(NULL);
		execve(sh.c_str(), args.data(), envp.data());
		fprintf(stderr, "linux: cannot run the root's /bin/sh: %s\n",
			strerror(errno));
		return 127;
	}

	if (isatty(STDOUT_FILENO)) {
		// the Terminal window's title
		printf("\033]0;Linux (Renguin)\007");
	}
	printf("Renguin Linux shell (%s). Type 'exit' to return to Renga.\n",
		alpine_release().c_str());
	fflush(stdout);

	// a login shell, so the root's /etc/profile (and renga.sh) runs
	std::string name = shell.substr(shell.rfind('/') + 1);
	std::string loginName = "-" + name;
	char* args[] = { (char*)loginName.c_str(), NULL };
	std::string hostShell = root_path(shell.c_str());
	execve(hostShell.c_str(), args, envp.data());
	fprintf(stderr, "linux: cannot start %s: %s\n", shell.c_str(),
		strerror(errno));
	return 127;
}

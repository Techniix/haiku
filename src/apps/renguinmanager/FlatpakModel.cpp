/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "FlatpakModel.h"

#include "RenguinView.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>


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


int
Run(const std::vector<BString>& arguments, BString* output)
{
	// linux /bin/sh -c '<script>' flatpak <arguments>: the script makes
	// the runtime directory Flatpak wants and runs flatpak with the
	// arguments as "$@" (no shell parses them)
	std::vector<const char*> argv;
	argv.push_back(kLinux);
	argv.push_back("/bin/sh");
	argv.push_back("-c");
	argv.push_back("[ -n \"$XDG_RUNTIME_DIR\" ] && mkdir -p "
		"\"$XDG_RUNTIME_DIR\"; exec flatpak --user \"$@\"");
	argv.push_back("flatpak");
	for (size_t i = 0; i < arguments.size(); i++)
		argv.push_back(arguments[i].String());
	argv.push_back(NULL);

	int fds[2];
	if (pipe(fds) != 0)
		return -1;
	pid_t pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		return -1;
	}
	if (pid == 0) {
		int null = open("/dev/null", O_RDONLY);
		if (null >= 0)
			dup2(null, 0);
		dup2(fds[1], 1);
		dup2(fds[1], 2);
		close(fds[0]);
		close(fds[1]);
		execv(kLinux, (char* const*)argv.data());
		_exit(127);
	}
	close(fds[1]);
	char buffer[4096];
	ssize_t length;
	while ((length = read(fds[0], buffer, sizeof(buffer))) > 0
		|| (length < 0 && errno == EINTR)) {
		if (length > 0 && output != NULL)
			output->Append(buffer, length);
	}
	close(fds[0]);
	int status;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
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
		if (section == "[Session Bus Policy]") {
			add_code(codes, "session-bus-names");
			continue;
		}
		if (section == "[System Bus Policy]") {
			add_code(codes, "system-bus-names");
			continue;
		}
		if (section != "[Context]")
			continue;
		int32 equals = line.FindFirst('=');
		if (equals < 0)
			continue;
		BString key, values;
		line.CopyInto(key, 0, equals);
		line.CopyInto(values, equals + 1, line.Length() - equals - 1);
		key.Trim();
		// each value ends with ';'; a leading '!' takes the right away
		values.Prepend(";");
		if (!values.EndsWith(";"))
			values << ";";
		if (key == "sockets") {
			static const char* const kSockets[][2] = {
				{ "wayland", "wayland" }, { "x11", "x11" },
				{ "fallback-x11", "x11" }, { "pulseaudio", "pulseaudio" },
				{ "session-bus", "session-bus" },
				{ "system-bus", "system-bus" } };
			for (size_t i = 0; i < sizeof(kSockets) / sizeof(kSockets[0]);
					i++) {
				BString item;
				item << ";" << kSockets[i][0] << ";";
				if (values.FindFirst(item) >= 0)
					add_code(codes, kSockets[i][1]);
			}
		} else if (key == "devices" && values.FindFirst(";all;") >= 0)
			add_code(codes, "devices");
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


status_t
AddFlathub(const char* source, BString& output)
{
	std::vector<BString> arguments;
	arguments.push_back("remote-add");
	arguments.push_back("--if-not-exists");
	arguments.push_back("--");
	arguments.push_back("flathub");
	arguments.push_back(source != NULL ? source : kFlathubRepo);
	return Run(arguments, &output) == 0 ? B_OK : B_ERROR;
}


}	// namespace RenguinFlatpak

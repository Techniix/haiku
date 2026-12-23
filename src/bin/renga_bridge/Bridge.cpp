/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "Bridge.h"

#include <algorithm>

#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>


static const char* const kLatestProtocol = "2025-06-18";
static const char* const kProtocols[]
	= {"2024-11-05", "2025-03-26", "2025-06-18"};

static const int kDefaultTimeout = 60;
static const int kMaxTimeout = 280;
	// Claude Code gives up on a silent HTTP call after five minutes.
static const int kMaxLogLines = 2000;
static const size_t kMaxTextBytes = 60 * 1024;
static const size_t kMaxImageBytes = 3500 * 1024;
static const size_t kMaxAuditBytes = 4 * 1024 * 1024;
static const int kResetLimit = 2;


struct ToolInfo {
	const char*	name;
	const char*	permission;		// NULL: available whenever the bridge is on
	bool		readOnly;
	const char*	description;
	const char*	schema;
};


static const ToolInfo kTools[] = {
	{"bridge_status", NULL, true,
		"Call this first in every session. Says which abilities the user has "
		"turned on, and whether a step was interrupted because the machine "
		"reset while it was running.",
		"{\"type\":\"object\",\"properties\":{}}"},
	{"system_info", "allow_logs", true,
		"Renga's version, hardware summary, uptime and disk space.",
		"{\"type\":\"object\",\"properties\":{}}"},
	{"read_log", "allow_logs", true,
		"The last lines of a system log, optionally only those containing a "
		"text. 'syslog' is this session, 'previous' the log file before it.",
		"{\"type\":\"object\",\"properties\":{"
		"\"log\":{\"type\":\"string\",\"enum\":[\"syslog\",\"previous\"]},"
		"\"lines\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":2000,"
		"\"description\":\"Default 200\"},"
		"\"contains\":{\"type\":\"string\",\"description\":"
		"\"Case-insensitive text to look for\"}}}"},
	{"crash_reports", "allow_logs", true,
		"Without a name: lists the kernel crash reports (kernel-*.txt) and "
		"the program crash reports (*.report), newest first. With a name from "
		"that list: the report itself.",
		"{\"type\":\"object\",\"properties\":{"
		"\"name\":{\"type\":\"string\"}}}"},
	{"run_command", "allow_commands", false,
		"Runs a shell command natively on Renga, outside the Linux "
		"environment, with the user's full rights. Use it for native tools "
		"such as pkgman, hey, lkpictl, listdev or a native build. Output is "
		"stdout and stderr together. For anything that may crash or reset the "
		"machine give risky_step: a short, stable name that is saved to disk "
		"first, so that the cause is known after the restart. For a job "
		"longer than the timeout, start it in the background with its output "
		"in a file.",
		"{\"type\":\"object\",\"required\":[\"command\"],\"properties\":{"
		"\"command\":{\"type\":\"string\"},"
		"\"directory\":{\"type\":\"string\",\"description\":"
		"\"Native path to run it in\"},"
		"\"timeout\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":280,"
		"\"description\":\"Seconds, default 60\"},"
		"\"risky_step\":{\"type\":\"string\"},"
		"\"force\":{\"type\":\"boolean\",\"description\":"
		"\"Run a risky step that has already reset the machine repeatedly. "
		"Ask the user first.\"}}}"},
	{"screenshot", "allow_screenshots", true,
		"A picture of the whole Renga desktop, or of the active window.",
		"{\"type\":\"object\",\"properties\":{"
		"\"active_window\":{\"type\":\"boolean\"}}}"},
	{"journal_begin", NULL, false,
		"Saves to disk what you are about to do, before a step that could "
		"crash the machine and is not run through run_command. Returns an ID "
		"for journal_finish.",
		"{\"type\":\"object\",\"required\":[\"step\"],\"properties\":{"
		"\"step\":{\"type\":\"string\",\"description\":"
		"\"Short, stable name of the step\"},"
		"\"note\":{\"type\":\"string\",\"description\":"
		"\"What to know when picking this up after a reset\"}}}"},
	{"journal_finish", NULL, false,
		"Marks a step from journal_begin as finished, with its outcome.",
		"{\"type\":\"object\",\"required\":[\"id\",\"result\"],"
		"\"properties\":{\"id\":{\"type\":\"string\"},"
		"\"result\":{\"type\":\"string\"}}}"},
};


static std::string
string_argument(const cJSON* arguments, const char* name)
{
	const cJSON* item = cJSON_GetObjectItemCaseSensitive(arguments, name);
	return cJSON_IsString(item) ? item->valuestring : "";
}


static int
integer_argument(const cJSON* arguments, const char* name, int fallback,
	int minimum, int maximum)
{
	const cJSON* item = cJSON_GetObjectItemCaseSensitive(arguments, name);
	if (!cJSON_IsNumber(item) || !isfinite(item->valuedouble))
		return fallback;
	return (int)std::min((double)maximum,
		std::max((double)minimum, item->valuedouble));
}


static bool
bool_argument(const cJSON* arguments, const char* name)
{
	return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(arguments, name));
}


static cJSON*
text_result(const std::string& text, bool isError = false)
{
	cJSON* result = cJSON_CreateObject();
	cJSON* content = cJSON_AddArrayToObject(result, "content");
	cJSON* item = cJSON_CreateObject();
	cJSON_AddStringToObject(item, "type", "text");
	cJSON_AddStringToObject(item, "text", valid_utf8(text).c_str());
	cJSON_AddItemToArray(content, item);
	cJSON_AddBoolToObject(result, "isError", isError);
	return result;
}


static std::string
print_and_delete(cJSON* object)
{
	char* text = cJSON_PrintUnformatted(object);
	std::string string = text != NULL ? text : "";
	cJSON_free(text);
	cJSON_Delete(object);
	return string;
}


static const char*
on_off(bool on)
{
	return on ? "on" : "off";
}


std::string
Bridge::Handle(const std::string& message)
{
	int errorCode = 0;
	std::string errorText;
	cJSON* result = NULL;
	const cJSON* id = NULL;

	cJSON* request = cJSON_ParseWithLength(message.data(), message.size());
	if (request == NULL) {
		errorCode = -32700;
		errorText = "Not valid JSON";
	} else {
		id = cJSON_GetObjectItemCaseSensitive(request, "id");
		const cJSON* method
			= cJSON_GetObjectItemCaseSensitive(request, "method");
		if (!cJSON_IsObject(request) || !cJSON_IsString(method)
			|| string_argument(request, "jsonrpc") != "2.0"
			|| (id != NULL && !cJSON_IsString(id) && !cJSON_IsNumber(id))) {
			errorCode = -32600;
			errorText = "Not a JSON-RPC 2.0 request";
			if (!cJSON_IsString(id) && !cJSON_IsNumber(id))
				id = NULL;
		} else if (id == NULL) {
			// A notification: nothing here acts on one.
			cJSON_Delete(request);
			return std::string();
		} else {
			result = _Dispatch(method->valuestring,
				cJSON_GetObjectItemCaseSensitive(request, "params"),
				errorCode, errorText);
		}
	}

	cJSON* answer = cJSON_CreateObject();
	cJSON_AddStringToObject(answer, "jsonrpc", "2.0");
	cJSON_AddItemToObject(answer, "id",
		id != NULL ? cJSON_Duplicate(id, true) : cJSON_CreateNull());
	if (result != NULL)
		cJSON_AddItemToObject(answer, "result", result);
	else {
		cJSON* error = cJSON_AddObjectToObject(answer, "error");
		cJSON_AddNumberToObject(error, "code", errorCode);
		cJSON_AddStringToObject(error, "message", errorText.c_str());
	}
	cJSON_Delete(request);
	return print_and_delete(answer);
}


cJSON*
Bridge::_Dispatch(const std::string& method, const cJSON* params,
	int& errorCode, std::string& errorText)
{
	if (method == "ping")
		return cJSON_CreateObject();

	if (method == "initialize") {
		std::string wanted = string_argument(params, "protocolVersion");
		std::string version = kLatestProtocol;
		for (const char* known : kProtocols) {
			if (wanted == known)
				version = wanted;
		}
		cJSON* result = cJSON_CreateObject();
		cJSON_AddStringToObject(result, "protocolVersion", version.c_str());
		cJSON* capabilities = cJSON_AddObjectToObject(result, "capabilities");
		cJSON_AddObjectToObject(capabilities, "tools");
		cJSON* info = cJSON_AddObjectToObject(result, "serverInfo");
		cJSON_AddStringToObject(info, "name", "renga_bridge");
		cJSON_AddStringToObject(info, "title", "Renga Bridge");
		cJSON_AddStringToObject(info, "version", "0.1");
		cJSON_AddStringToObject(result, "instructions",
			"These tools act on Renga itself, not on the Linux environment "
			"you may be running in. Call bridge_status first: it says whether "
			"the last session ended in a reset, and in which step. Name every "
			"step that could crash the machine, and do not repeat one that "
			"has reset it without a reason to expect a different outcome.");
		return result;
	}

	if (method == "tools/list")
		return _ListTools();

	if (method == "tools/call") {
		std::string name = string_argument(params, "name");
		for (const ToolInfo& tool : kTools) {
			if (name == tool.name) {
				return _CallTool(name,
					cJSON_GetObjectItemCaseSensitive(params, "arguments"));
			}
		}
		errorCode = -32602;
		errorText = "Unknown tool";
		return NULL;
	}

	errorCode = -32601;
	errorText = "Method not found";
	return NULL;
}


cJSON*
Bridge::_ListTools()
{
	// All of them, also those turned off: a client asks for the list once,
	// and the user may turn something on later.
	cJSON* result = cJSON_CreateObject();
	cJSON* list = cJSON_AddArrayToObject(result, "tools");
	for (const ToolInfo& tool : kTools) {
		cJSON* item = cJSON_CreateObject();
		cJSON_AddStringToObject(item, "name", tool.name);
		cJSON_AddStringToObject(item, "description", tool.description);
		cJSON_AddItemToObject(item, "inputSchema", cJSON_Parse(tool.schema));
		cJSON* annotations = cJSON_AddObjectToObject(item, "annotations");
		cJSON_AddBoolToObject(annotations, "readOnlyHint", tool.readOnly);
		if (!tool.readOnly) {
			cJSON_AddBoolToObject(annotations, "destructiveHint",
				strcmp(tool.name, "run_command") == 0);
		}
		cJSON_AddItemToArray(list, item);
	}
	return result;
}


cJSON*
Bridge::_CallTool(const std::string& name, const cJSON* arguments)
{
	const ToolInfo* tool = kTools;
	while (name != tool->name)
		tool++;

	Settings settings;
	bool allowed = settings.Flag("enabled")
		&& (tool->permission == NULL || settings.Flag(tool->permission));
	_Audit(name, arguments, allowed);

	if (!settings.Flag("enabled")) {
		return text_result("Renga Bridge is turned off. Only the user can turn "
			"it on, with: renga_bridge on", true);
	}
	if (!allowed) {
		return text_result("The user has not allowed this. Only they can, "
			"with: renga_bridge allow "
			+ std::string(tool->permission + strlen("allow_")), true);
	}

	if (name == "bridge_status")
		return _Status(settings);
	if (name == "system_info")
		return _SystemInfo();
	if (name == "read_log")
		return _ReadLog(settings, arguments);
	if (name == "crash_reports")
		return _CrashReports(settings, arguments);
	if (name == "run_command")
		return _RunCommand(arguments);
	if (name == "screenshot")
		return _Screenshot(arguments);
	if (name == "journal_begin")
		return _JournalBegin(arguments);
	return _JournalFinish(arguments);
}


// #pragma mark - tools


cJSON*
Bridge::_Status(const Settings& settings)
{
	std::string text = "Allowed: logs ";
	text += on_off(settings.Flag("allow_logs"));
	text += ", commands ";
	text += on_off(settings.Flag("allow_commands"));
	text += ", screenshots ";
	text += on_off(settings.Flag("allow_screenshots"));
	text += "\n";

	std::string boot = boot_id();
	if (boot.empty()) {
		return text_result(text + "Warning: this boot cannot be identified, so "
			"interrupted steps cannot be told from running ones.\n", true);
	}

	std::vector<Journal::Entry> entries = fJournal.Entries();

	// The newest step of the last earlier boot tells how that boot ended.
	const Journal::Entry* last = NULL;
	for (const Journal::Entry& entry : entries) {
		if (entry.boot != boot)
			last = &entry;
	}
	std::string interrupted;
	if (last != NULL) {
		for (const Journal::Entry& entry : entries) {
			if (entry.boot != last->boot || !entry.Interrupted(boot))
				continue;
			interrupted += "- " + entry.step + ", started "
				+ time_string(entry.started);
			int resets = fJournal.ResetsInARow(entry.step);
			if (resets > 1) {
				interrupted += ", interrupted " + std::to_string(resets)
					+ " times in a row";
			}
			if (!entry.note.empty())
				interrupted += "\n  Note: " + entry.note;
			interrupted += "\n";
		}
	}
	if (!interrupted.empty()) {
		text += "The machine restarted while this was running:\n"
			+ interrupted + "It may be the cause. Look at crash_reports and at "
			"read_log with log=previous before running it again.\n";
	} else
		text += "No step was interrupted by a restart.\n";

	std::string open;
	for (const Journal::Entry& entry : entries) {
		if (entry.boot == boot && entry.finished == 0)
			open += "- " + entry.step + " (ID " + entry.id + ")\n";
	}
	if (!open.empty())
		text += "Started in this session and not finished:\n" + open;

	return text_result(text);
}


cJSON*
Bridge::_SystemInfo()
{
	CommandResult result = run_program({"/bin/sh", "-c",
		"uname -a; echo; uptime; echo; sysinfo 2>/dev/null | head -n 40; echo; "
		"df 2>/dev/null"}, "", 20);
	return text_result(result.startError.empty()
		? result.output : result.startError, !result.startError.empty());
}


static std::string
lower_case(std::string text)
{
	for (char& c : text) {
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
	}
	return text;
}


cJSON*
Bridge::_ReadLog(const Settings& settings, const cJSON* arguments)
{
	std::string directory = settings.Value("log_directory");
	std::vector<std::string> paths;
	if (string_argument(arguments, "log") == "previous") {
		// syslog_daemon numbers old logs; older releases used ".old".
		paths = {directory + "/syslog.1", directory + "/syslog.old"};
	} else
		paths = {directory + "/syslog"};

	std::string data;
	bool found = false;
	for (const std::string& path : paths) {
		if (read_file(path, 8 * 1024 * 1024, data)) {
			found = true;
			break;
		}
	}
	if (!found)
		return text_result("There is no such log in " + directory, true);

	int wanted = integer_argument(arguments, "lines", 200, 1, kMaxLogLines);
	std::string filter = lower_case(string_argument(arguments, "contains"));

	std::vector<std::string> lines;
	size_t bytes = 0;
	size_t end = data.size();
	if (end > 0 && data[end - 1] == '\n')
		end--;
	while ((int)lines.size() < wanted && bytes < kMaxTextBytes && end > 0) {
		size_t newline = data.rfind('\n', end - 1);
		size_t start = newline == std::string::npos ? 0 : newline + 1;
		std::string line = data.substr(start, end - start);
		if (filter.empty()
			|| lower_case(line).find(filter) != std::string::npos) {
			if (line.size() > 2000)
				line = line.substr(0, 2000) + " [...]";
			bytes += line.size() + 1;
			lines.push_back(line);
		}
		if (newline == std::string::npos)
			break;
		end = newline;
	}
	if (lines.empty())
		return text_result("No matching lines.");

	std::string text;
	for (auto line = lines.rbegin(); line != lines.rend(); ++line)
		text += *line + "\n";
	return text_result(text);
}


struct Report {
	std::string	name;
	std::string	path;
	long long	modified;
	long long	size;
};


static void
add_reports(const std::string& directory, const char* prefix,
	const char* suffix, std::vector<Report>& reports)
{
	DIR* dir = opendir(directory.c_str());
	if (dir == NULL)
		return;
	while (struct dirent* entry = readdir(dir)) {
		std::string name = entry->d_name;
		size_t prefixLength = strlen(prefix);
		size_t suffixLength = strlen(suffix);
		if (name.size() <= prefixLength + suffixLength
			|| name.compare(0, prefixLength, prefix) != 0
			|| name.compare(name.size() - suffixLength, suffixLength, suffix)
				!= 0) {
			continue;
		}
		std::string path = directory + "/" + name;
		struct stat info;
		if (lstat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode)) {
			reports.push_back({name, path, (long long)info.st_mtime,
				(long long)info.st_size});
		}
	}
	closedir(dir);
}


cJSON*
Bridge::_CrashReports(const Settings& settings, const cJSON* arguments)
{
	std::vector<Report> reports;
	add_reports(settings.Value("crash_directory"), "kernel-", ".txt", reports);
	std::string settingsDirectory = Settings::Directory();
	std::string home = settingsDirectory.substr(0, settingsDirectory.size()
		- strlen("/config/settings/renga_bridge"));
	add_reports(home + "/Desktop", "", ".report", reports);
	std::sort(reports.begin(), reports.end(),
		[](const Report& a, const Report& b) {
			return a.modified > b.modified;
		});

	std::string wanted = string_argument(arguments, "name");
	if (wanted.empty()) {
		if (reports.empty())
			return text_result("There are no crash reports.");
		std::string text;
		size_t count = std::min(reports.size(), (size_t)50);
		for (size_t i = 0; i < count; i++) {
			text += time_string(reports[i].modified) + "  " + reports[i].name
				+ "  (" + std::to_string(reports[i].size) + " bytes)\n";
		}
		if (reports.size() > count) {
			text += "and " + std::to_string(reports.size() - count)
				+ " older ones\n";
		}
		return text_result(text);
	}

	// Only names from the list: this tool does not open arbitrary files.
	for (const Report& report : reports) {
		if (report.name != wanted)
			continue;
		CommandResult content = run_program({"cat", report.path}, "", 20);
		return text_result(content.output, content.exitCode != 0);
	}
	return text_result("There is no crash report with that name.", true);
}


cJSON*
Bridge::_RunCommand(const cJSON* arguments)
{
	std::string command = string_argument(arguments, "command");
	if (command.empty())
		return text_result("No command given.", true);
	std::string step = string_argument(arguments, "risky_step");
	int timeout = integer_argument(arguments, "timeout", kDefaultTimeout, 1,
		kMaxTimeout);

	std::string id;
	if (!step.empty()) {
		int resets = fJournal.ResetsInARow(step);
		if (resets >= kResetLimit && !bool_argument(arguments, "force")) {
			return text_result("Not run: \"" + step + "\" was interrupted by a "
				"restart " + std::to_string(resets) + " times in a row. Find "
				"out why first. To run it anyway, ask the user, then set "
				"force.", true);
		}
		id = fJournal.Begin(step, command);
		if (id.empty()) {
			return text_result("Not run: the step could not be saved to disk "
				"first, so a reset would leave no trace of it.", true);
		}
		// What the machine was already writing should survive too.
		sync();
	}

	CommandResult result = run_program({"/bin/sh", "-c", command},
		string_argument(arguments, "directory"), timeout);

	std::string outcome;
	if (!result.startError.empty())
		outcome = "could not start: " + result.startError;
	else if (result.timedOut)
		outcome = "ended after " + std::to_string(timeout) + " s (timeout)";
	else if (result.signal != 0)
		outcome = "ended by signal " + std::to_string(result.signal);
	else
		outcome = "exit code " + std::to_string(result.exitCode);

	if (!id.empty()) {
		std::string error;
		if (!fJournal.Finish(id, outcome, error))
			outcome += "\nWarning: " + error;
	}
	return text_result(outcome + "\n" + result.output,
		!result.startError.empty() || result.timedOut || result.signal != 0
			|| result.exitCode != 0);
}


cJSON*
Bridge::_Screenshot(const cJSON* arguments)
{
	std::string path = Settings::PathFor(
		("screenshot-" + random_hex(4) + ".png").c_str());
	std::vector<std::string> command = {"screenshot", "-s"};
	if (bool_argument(arguments, "active_window")) {
		command.push_back("-w");
		command.push_back("-b");
	}
	// The file name comes last; PNG is the tool's default format.
	command.push_back(path);
	CommandResult result = run_program(command, "", 20);

	std::string image;
	bool read = read_file(path, kMaxImageBytes + 1, image);
	unlink(path.c_str());
	if (!result.startError.empty()) {
		return text_result("The screenshot program could not be started: "
			+ result.startError, true);
	}
	if (!read || image.size() < 8 || image.compare(1, 3, "PNG") != 0) {
		return text_result("No screenshot was made. " + result.output, true);
	}
	if (image.size() > kMaxImageBytes) {
		return text_result("The screenshot is too large to send. Try "
			"active_window.", true);
	}

	cJSON* answer = cJSON_CreateObject();
	cJSON* content = cJSON_AddArrayToObject(answer, "content");
	cJSON* item = cJSON_CreateObject();
	cJSON_AddStringToObject(item, "type", "image");
	cJSON_AddStringToObject(item, "data", base64(image).c_str());
	cJSON_AddStringToObject(item, "mimeType", "image/png");
	cJSON_AddItemToArray(content, item);
	cJSON_AddBoolToObject(answer, "isError", false);
	return answer;
}


cJSON*
Bridge::_JournalBegin(const cJSON* arguments)
{
	std::string step = string_argument(arguments, "step");
	if (step.empty())
		return text_result("The step needs a name.", true);
	int resets = fJournal.ResetsInARow(step);
	std::string id = fJournal.Begin(step, string_argument(arguments, "note"));
	if (id.empty()) {
		return text_result("The step could not be saved. Do not go on with it.",
			true);
	}
	sync();
	std::string text = "Saved. ID " + id;
	if (resets > 0) {
		text += "\nWarning: this step was interrupted by a restart "
			+ std::to_string(resets) + " time(s) in a row.";
	}
	return text_result(text);
}


cJSON*
Bridge::_JournalFinish(const cJSON* arguments)
{
	std::string error;
	if (!fJournal.Finish(string_argument(arguments, "id"),
			string_argument(arguments, "result"), error)) {
		return text_result("Not saved: " + error, true);
	}
	return text_result("Saved.");
}


// Every call is on record for the user, including those that were refused.
void
Bridge::_Audit(const std::string& name, const cJSON* arguments, bool allowed)
{
	std::string line = time_string(time(NULL)) + (allowed ? "  " : "  REFUSED ")
		+ name;
	if (arguments != NULL) {
		char* text = cJSON_PrintUnformatted(arguments);
		if (text != NULL) {
			std::string detail = text;
			if (detail.size() > 4000)
				detail = detail.substr(0, 4000) + " [...]";
			line += " " + detail;
		}
		cJSON_free(text);
	}

	std::lock_guard<std::mutex> locker(fAuditLock);
	std::string path = Settings::PathFor("audit.log");
	struct stat info;
	if (stat(path.c_str(), &info) == 0 && (size_t)info.st_size > kMaxAuditBytes)
		rename(path.c_str(), (path + ".old").c_str());
	write_file_synced(path, line + "\n", true);
}

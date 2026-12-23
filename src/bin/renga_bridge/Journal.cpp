/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "Journal.h"

#include <time.h>

#include "Support.h"
#include "cjson/cJSON.h"


static const size_t kMaxJournalSize = 1024 * 1024;


static std::string
string_item(const cJSON* object, const char* name)
{
	const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, name);
	return cJSON_IsString(item) ? item->valuestring : "";
}


std::string
Journal::Begin(const std::string& step, const std::string& note)
{
	std::lock_guard<std::mutex> locker(fLock);

	std::string id = random_hex(4);
	std::string boot = boot_id();
	if (id.empty() || boot.empty())
		return std::string();

	cJSON* object = cJSON_CreateObject();
	cJSON_AddStringToObject(object, "event", "begin");
	cJSON_AddStringToObject(object, "id", id.c_str());
	cJSON_AddStringToObject(object, "step", valid_utf8(step).c_str());
	cJSON_AddStringToObject(object, "note", valid_utf8(note).c_str());
	cJSON_AddStringToObject(object, "boot", boot.c_str());
	cJSON_AddNumberToObject(object, "time", (double)time(NULL));
	char* line = cJSON_PrintUnformatted(object);
	bool ok = line != NULL && _Append(line);
	cJSON_free(line);
	cJSON_Delete(object);
	return ok ? id : std::string();
}


bool
Journal::Finish(const std::string& id, const std::string& result,
	std::string& error)
{
	std::lock_guard<std::mutex> locker(fLock);

	bool known = false;
	for (const Entry& entry : _Read()) {
		if (entry.id != id)
			continue;
		known = true;
		if (entry.finished != 0) {
			error = "step " + id + " is already finished";
			return false;
		}
		if (entry.boot != boot_id()) {
			// Its outcome is already known: the machine went down.
			error = "step " + id + " was interrupted by a restart and stays "
				"recorded that way";
			return false;
		}
	}
	if (!known) {
		error = "no step with the ID " + id;
		return false;
	}

	cJSON* object = cJSON_CreateObject();
	cJSON_AddStringToObject(object, "event", "finish");
	cJSON_AddStringToObject(object, "id", id.c_str());
	cJSON_AddStringToObject(object, "result", valid_utf8(result).c_str());
	cJSON_AddNumberToObject(object, "time", (double)time(NULL));
	char* line = cJSON_PrintUnformatted(object);
	bool ok = line != NULL && _Append(line);
	cJSON_free(line);
	cJSON_Delete(object);
	if (!ok)
		error = "the journal could not be written";
	return ok;
}


std::vector<Journal::Entry>
Journal::Entries()
{
	std::lock_guard<std::mutex> locker(fLock);
	return _Read();
}


int
Journal::ResetsInARow(const std::string& step)
{
	std::string boot = boot_id();
	std::vector<Entry> entries = Entries();
	std::string name = valid_utf8(step);
	int count = 0;
	for (auto entry = entries.rbegin(); entry != entries.rend(); ++entry) {
		if (entry->step != name)
			continue;
		if (!entry->Interrupted(boot))
			break;
		count++;
	}
	return count;
}


bool
Journal::_Append(const std::string& line)
{
	std::string path = Settings::PathFor("journal.jsonl");
	// A reset may have cut the last line short: start on a new one, so that
	// only the damaged line is lost. Empty lines are skipped when reading.
	return write_file_synced(path, "\n" + line + "\n", true);
}


std::vector<Journal::Entry>
Journal::_Read()
{
	std::vector<Entry> entries;
	std::string data;
	if (!read_file(Settings::PathFor("journal.jsonl"), kMaxJournalSize, data))
		return entries;

	size_t start = 0;
	while (start < data.size()) {
		size_t end = data.find('\n', start);
		if (end == std::string::npos)
			end = data.size();
		std::string line = data.substr(start, end - start);
		start = end + 1;

		cJSON* object = cJSON_ParseWithLength(line.data(), line.size());
		if (object == NULL)
			continue;
		std::string event = string_item(object, "event");
		std::string id = string_item(object, "id");
		const cJSON* time = cJSON_GetObjectItemCaseSensitive(object, "time");
		long long when = cJSON_IsNumber(time) ? (long long)time->valuedouble : 0;
		if (event == "begin" && !id.empty()) {
			Entry entry;
			entry.id = id;
			entry.step = string_item(object, "step");
			entry.note = string_item(object, "note");
			entry.boot = string_item(object, "boot");
			entry.started = when;
			entries.push_back(entry);
		} else if (event == "finish") {
			for (Entry& entry : entries) {
				if (entry.id == id) {
					entry.finished = when > 0 ? when : 1;
					entry.result = string_item(object, "result");
				}
			}
		}
		cJSON_Delete(object);
	}
	return entries;
}

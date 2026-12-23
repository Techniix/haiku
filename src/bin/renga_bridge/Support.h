/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef SUPPORT_H
#define SUPPORT_H


#include <map>
#include <mutex>
#include <string>
#include <vector>


// The bridge's switches, in ~/config/settings/renga_bridge/settings as
// "key value" lines. They are read again for every request, so turning
// something off takes effect at once, without restarting the server.
class Settings {
public:
								Settings();

			void				Load();
			bool				Save() const;

			bool				Flag(const char* key) const;
			std::string			Value(const char* key) const;
			void				Set(const char* key, const std::string& value);

	static	const std::string&	Directory();
	static	std::string			PathFor(const char* leaf);

private:
			std::map<std::string, std::string> fValues;
};


struct CommandResult {
	int		exitCode = -1;
	int		signal = 0;
	bool	timedOut = false;
	std::string startError;
	std::string output;
	size_t	droppedBytes = 0;
};


// Runs a program with stdin closed and stdout and stderr merged. On a timeout
// its whole process group is ended.
CommandResult run_program(const std::vector<std::string>& arguments,
	const std::string& directory, int timeoutSeconds);

bool read_file(const std::string& path, size_t maxBytes, std::string& data);
bool write_file_synced(const std::string& path, const std::string& data,
	bool append);
bool make_directories(const std::string& path);

std::string random_hex(size_t bytes);
std::string base64(const std::string& data);
std::string valid_utf8(const std::string& text);
std::string time_string(long long seconds);

// An identifier that changes with each boot and with nothing else.
std::string boot_id();


#endif	// SUPPORT_H

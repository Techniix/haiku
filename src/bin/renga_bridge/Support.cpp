/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "Support.h"

#include <algorithm>
#include <initializer_list>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>


// Output kept from a program: the start and the end, where the useful lines
// are. What falls between them is counted, not kept.
static const size_t kKeepHead = 16 * 1024;
static const size_t kKeepTail = 40 * 1024;


static const struct {
	const char*	key;
	const char*	value;
} kDefaults[] = {
	// Everything is off until the user turns it on.
	{"enabled", "off"},
	{"allow_logs", "off"},
	{"allow_commands", "off"},
	{"allow_screenshots", "off"},
	{"port", "7717"},
	{"log_directory", "/var/log"},
	{"crash_directory", "/boot/system/var/log/crash"},
};


Settings::Settings()
{
	Load();
}


void
Settings::Load()
{
	fValues.clear();
	for (const auto& entry : kDefaults)
		fValues[entry.key] = entry.value;

	std::string data;
	if (!read_file(PathFor("settings"), 64 * 1024, data))
		return;

	size_t start = 0;
	while (start < data.size()) {
		size_t end = data.find('\n', start);
		if (end == std::string::npos)
			end = data.size();
		std::string line = data.substr(start, end - start);
		start = end + 1;

		size_t space = line.find(' ');
		if (line.empty() || line[0] == '#' || space == std::string::npos)
			continue;
		std::string key = line.substr(0, space);
		if (fValues.count(key) != 0)
			fValues[key] = line.substr(space + 1);
	}
}


bool
Settings::Save() const
{
	std::string data = "# Renga Bridge settings. Change them with the "
		"renga_bridge command.\n";
	for (const auto& entry : fValues)
		data += entry.first + " " + entry.second + "\n";

	// Replace the file in one step: a reset must not leave half of it.
	std::string path = PathFor("settings");
	std::string temporary = path + ".new";
	unlink(temporary.c_str());
	return write_file_synced(temporary, data, false)
		&& rename(temporary.c_str(), path.c_str()) == 0;
}


bool
Settings::Flag(const char* key) const
{
	return Value(key) == "on";
}


std::string
Settings::Value(const char* key) const
{
	auto found = fValues.find(key);
	return found != fValues.end() ? found->second : std::string();
}


void
Settings::Set(const char* key, const std::string& value)
{
	fValues[key] = value;
}


/*static*/ const std::string&
Settings::Directory()
{
	static const std::string directory = [] {
		const char* home = getenv("HOME");
		std::string path = home != NULL && home[0] != '\0'
			? home : "/boot/home";
		path += "/config/settings/renga_bridge";
		make_directories(path);
		chmod(path.c_str(), 0700);
		return path;
	}();
	return directory;
}


/*static*/ std::string
Settings::PathFor(const char* leaf)
{
	return Directory() + "/" + leaf;
}


// #pragma mark - programs


static long long
monotonic_ms()
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec * 1000LL + now.tv_nsec / 1000000;
}


CommandResult
run_program(const std::vector<std::string>& arguments,
	const std::string& directory, int timeoutSeconds)
{
	CommandResult result;

	// Everything the child needs is prepared before the fork: other threads
	// may hold the allocator's lock at that moment.
	std::vector<char*> argv;
	for (const std::string& argument : arguments)
		argv.push_back(const_cast<char*>(argument.c_str()));
	argv.push_back(NULL);

	int output[2];
	int status[2];
	if (pipe(output) != 0) {
		result.startError = strerror(errno);
		return result;
	}
	if (pipe(status) != 0) {
		result.startError = strerror(errno);
		close(output[0]);
		close(output[1]);
		return result;
	}
	for (int fd : {output[0], output[1], status[0], status[1]})
		fcntl(fd, F_SETFD, FD_CLOEXEC);

	pid_t child = fork();
	if (child < 0) {
		result.startError = strerror(errno);
		for (int fd : {output[0], output[1], status[0], status[1]})
			close(fd);
		return result;
	}

	if (child == 0) {
		setpgid(0, 0);
		signal(SIGPIPE, SIG_DFL);
		int null = open("/dev/null", O_RDONLY);
		if (null >= 0)
			dup2(null, STDIN_FILENO);
		dup2(output[1], STDOUT_FILENO);
		dup2(output[1], STDERR_FILENO);
		if (directory.empty() || chdir(directory.c_str()) == 0)
			execvp(argv[0], argv.data());
		int error = errno;
		ssize_t ignored = write(status[1], &error, sizeof(error));
		(void)ignored;
		_exit(127);
	}

	setpgid(child, child);
	close(output[1]);
	close(status[1]);

	int startError = 0;
	ssize_t got;
	do {
		got = read(status[0], &startError, sizeof(startError));
	} while (got < 0 && errno == EINTR);
	close(status[0]);
	if (got == (ssize_t)sizeof(startError))
		result.startError = strerror(startError);

	std::string tail;
	fcntl(output[0], F_SETFL, O_NONBLOCK);
	long long deadline = monotonic_ms() + timeoutSeconds * 1000LL;
	long long drainUntil = -1;
	long long killAt = -1;
	bool open = true;
	bool running = true;
	int childStatus = 0;

	while (running || (open && monotonic_ms() < drainUntil)) {
		if (open) {
			struct pollfd poller = {output[0], POLLIN, 0};
			poll(&poller, 1, 50);
			char buffer[16384];
			// A bounded number of reads per round, so that a program that
			// never stops writing cannot keep the timeout from being seen.
			for (int i = 0; i < 64; i++) {
				ssize_t bytes = read(output[0], buffer, sizeof(buffer));
				if (bytes < 0) {
					if (errno != EAGAIN && errno != EWOULDBLOCK
						&& errno != EINTR) {
						open = false;
					}
					break;
				}
				if (bytes == 0) {
					open = false;
					break;
				}
				size_t head = 0;
				if (result.output.size() < kKeepHead) {
					head = std::min((size_t)bytes,
						kKeepHead - result.output.size());
					result.output.append(buffer, head);
				}
				tail.append(buffer + head, bytes - head);
				if (tail.size() > 2 * kKeepTail) {
					size_t drop = tail.size() - kKeepTail;
					tail.erase(0, drop);
					result.droppedBytes += drop;
				}
			}
		} else
			usleep(20000);

		long long now = monotonic_ms();
		if (running) {
			pid_t ended = waitpid(child, &childStatus, WNOHANG);
			if (ended == child || (ended < 0 && errno != EINTR)) {
				running = false;
				// A background program may keep the pipe open for ever; only
				// what is already on its way is still collected.
				drainUntil = now + 300;
			} else if (killAt >= 0) {
				if (now >= killAt)
					kill(-child, SIGKILL);
			} else if (now >= deadline) {
				result.timedOut = true;
				kill(-child, SIGTERM);
				killAt = now + 2000;
			}
		}
	}
	if (result.timedOut)
		kill(-child, SIGKILL);
	close(output[0]);

	if (WIFEXITED(childStatus))
		result.exitCode = WEXITSTATUS(childStatus);
	else if (WIFSIGNALED(childStatus))
		result.signal = WTERMSIG(childStatus);

	if (tail.size() > kKeepTail) {
		size_t drop = tail.size() - kKeepTail;
		tail.erase(0, drop);
		result.droppedBytes += drop;
	}
	if (result.droppedBytes > 0) {
		result.output += "\n[... " + std::to_string(result.droppedBytes)
			+ " bytes left out ...]\n";
	}
	result.output += tail;
	return result;
}


// #pragma mark - files


bool
read_file(const std::string& path, size_t maxBytes, std::string& data)
{
	data.clear();
	int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	struct stat info;
	if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
		close(fd);
		return false;
	}
	// The end of a long file is the part that matters for a log.
	if ((unsigned long long)info.st_size > maxBytes)
		lseek(fd, info.st_size - (off_t)maxBytes, SEEK_SET);

	char buffer[65536];
	while (data.size() < maxBytes) {
		ssize_t bytes = read(fd, buffer,
			std::min(sizeof(buffer), maxBytes - data.size()));
		if (bytes < 0 && errno == EINTR)
			continue;
		if (bytes < 0) {
			close(fd);
			return false;
		}
		if (bytes == 0)
			break;
		data.append(buffer, bytes);
	}
	close(fd);
	return true;
}


bool
write_file_synced(const std::string& path, const std::string& data,
	bool append)
{
	int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC
		| (append ? O_APPEND : O_TRUNC), 0600);
	if (fd < 0)
		return false;
	size_t written = 0;
	bool ok = true;
	while (written < data.size()) {
		ssize_t bytes = write(fd, data.data() + written,
			data.size() - written);
		if (bytes < 0 && errno == EINTR)
			continue;
		if (bytes <= 0) {
			ok = false;
			break;
		}
		written += bytes;
	}
	if (fsync(fd) != 0)
		ok = false;
	close(fd);

	// The entry in the directory has to survive a reset as well.
	std::string parent = path.substr(0, path.rfind('/'));
	int directory = open(parent.c_str(), O_RDONLY | O_CLOEXEC);
	if (directory >= 0) {
		fsync(directory);
		close(directory);
	}
	return ok;
}


bool
make_directories(const std::string& path)
{
	for (size_t slash = path.find('/', 1); ; slash = path.find('/', slash + 1)) {
		mkdir(path.substr(0, slash).c_str(), 0755);
		if (slash == std::string::npos)
			break;
	}
	struct stat info;
	return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}


// #pragma mark - text


std::string
random_hex(size_t bytes)
{
	std::string raw(bytes, '\0');
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	size_t have = 0;
	while (fd >= 0 && have < bytes) {
		ssize_t got = read(fd, &raw[have], bytes - have);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;
		have += got;
	}
	if (fd >= 0)
		close(fd);
	if (have < bytes)
		return std::string();

	static const char kDigits[] = "0123456789abcdef";
	std::string text;
	for (unsigned char byte : raw) {
		text += kDigits[byte >> 4];
		text += kDigits[byte & 15];
	}
	return text;
}


std::string
base64(const std::string& data)
{
	static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
		"abcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string text;
	text.reserve((data.size() + 2) / 3 * 4);
	for (size_t i = 0; i < data.size(); i += 3) {
		size_t left = data.size() - i;
		unsigned value = (unsigned char)data[i] << 16;
		if (left > 1)
			value |= (unsigned char)data[i + 1] << 8;
		if (left > 2)
			value |= (unsigned char)data[i + 2];
		text += kAlphabet[value >> 18];
		text += kAlphabet[(value >> 12) & 63];
		text += left > 1 ? kAlphabet[(value >> 6) & 63] : '=';
		text += left > 2 ? kAlphabet[value & 63] : '=';
	}
	return text;
}


// JSON has to be UTF-8, and logs are not always. Bytes that are not part of a
// valid character become '?'; so do control characters a terminal would use.
std::string
valid_utf8(const std::string& text)
{
	std::string clean;
	clean.reserve(text.size());
	for (size_t i = 0; i < text.size();) {
		unsigned char first = text[i];
		size_t length = first < 0x80 ? 1 : first >= 0xc2 && first < 0xe0 ? 2
			: first >= 0xe0 && first < 0xf0 ? 3
			: first >= 0xf0 && first < 0xf5 ? 4 : 0;
		bool valid = length > 0 && i + length <= text.size();
		for (size_t j = 1; valid && j < length; j++)
			valid = ((unsigned char)text[i + j] & 0xc0) == 0x80;
		if (valid && length > 2) {
			// No overlong forms, surrogates or values above U+10FFFF.
			unsigned char second = text[i + 1];
			valid = !((first == 0xe0 && second < 0xa0)
				|| (first == 0xed && second > 0x9f)
				|| (first == 0xf0 && second < 0x90)
				|| (first == 0xf4 && second > 0x8f));
		}
		if (valid && length == 1 && (first == 0x7f || (first < 0x20
				&& first != '\n' && first != '\t' && first != '\r'))) {
			valid = false;
		}
		if (valid) {
			clean.append(text, i, length);
			i += length;
		} else {
			clean += '?';
			i++;
		}
	}
	return clean;
}


std::string
time_string(long long seconds)
{
	time_t time = (time_t)seconds;
	struct tm local;
	char buffer[64];
	if (localtime_r(&time, &local) == NULL
		|| strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &local) == 0)
		return "unknown time";
	return buffer;
}


// Shared memory objects are kept in a ramfs that launch_daemon mounts empty at
// each boot, and they outlive the programs that made them: exactly the life of
// one boot. The clock would not do, since it can be set while running.
std::string
boot_id()
{
	std::string name = "/renga_bridge_boot_" + std::to_string(getuid());
	for (int attempt = 0; attempt < 50; attempt++) {
		int fd = shm_open(name.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
		if (fd >= 0) {
			std::string id = random_hex(8);
			if (id.empty() || ftruncate(fd, id.size()) != 0) {
				close(fd);
				shm_unlink(name.c_str());
				return std::string();
			}
			void* memory = mmap(NULL, id.size(), PROT_READ | PROT_WRITE,
				MAP_SHARED, fd, 0);
			close(fd);
			if (memory == MAP_FAILED) {
				shm_unlink(name.c_str());
				return std::string();
			}
			memcpy(memory, id.data(), id.size());
			munmap(memory, id.size());
			return id;
		}
		if (errno != EEXIST)
			return std::string();

		fd = shm_open(name.c_str(), O_RDONLY, 0);
		if (fd < 0)
			continue;
		struct stat info;
		std::string id;
		if (fstat(fd, &info) == 0 && info.st_size >= 16) {
			void* memory = mmap(NULL, 16, PROT_READ, MAP_SHARED, fd, 0);
			if (memory != MAP_FAILED) {
				id.assign((const char*)memory, 16);
				munmap(memory, 16);
			}
		}
		close(fd);
		// Another bridge may be between creating and filling it.
		if (id.size() == 16 && id.find('\0') == std::string::npos)
			return id;
		usleep(10000);
	}
	return std::string();
}

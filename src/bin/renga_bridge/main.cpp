/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


// Renga Bridge: gives an AI assistant such as Claude Code a small, switchable
// set of native abilities, through the Model Context Protocol. See
// docs/design/renga-bridge.md.


#include <atomic>
#include <initializer_list>
#include <string>
#include <thread>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "Bridge.h"
#include "Support.h"


static const size_t kMaxHeaderBytes = 16 * 1024;
static const size_t kMaxBodyBytes = 1024 * 1024;
static const int kMaxConnections = 16;

static std::atomic<int> sConnections(0);


static std::string
read_token()
{
	std::string token;
	read_file(Settings::PathFor("token"), 256, token);
	while (!token.empty() && (token.back() == '\n' || token.back() == '\r'))
		token.pop_back();
	return token.size() >= 32 ? token : std::string();
}


static bool
create_token()
{
	std::string token = random_hex(32);
	std::string path = Settings::PathFor("token");
	unlink(path.c_str());
	return !token.empty() && write_file_synced(path, token + "\n", false);
}


// Takes the same time wherever the first difference is.
static bool
same_secret(const std::string& a, const std::string& b)
{
	if (a.size() != b.size() || a.empty())
		return false;
	unsigned char difference = 0;
	for (size_t i = 0; i < a.size(); i++)
		difference |= (unsigned char)(a[i] ^ b[i]);
	return difference == 0;
}


// #pragma mark - HTTP


static bool
send_all(int socket, const std::string& data)
{
	size_t sent = 0;
	while (sent < data.size()) {
		ssize_t bytes = send(socket, data.data() + sent, data.size() - sent, 0);
		if (bytes < 0 && errno == EINTR)
			continue;
		if (bytes <= 0)
			return false;
		sent += bytes;
	}
	return true;
}


static void
send_answer(int socket, const char* status, const std::string& body,
	const char* type = "application/json", const char* extra = "")
{
	std::string answer = std::string("HTTP/1.1 ") + status + "\r\n";
	if (!body.empty())
		answer += std::string("Content-Type: ") + type + "\r\n";
	answer += "Content-Length: " + std::to_string(body.size())
		+ "\r\nCache-Control: no-store\r\nConnection: close\r\n" + extra
		+ "\r\n" + body;
	send_all(socket, answer);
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


// The value of a header; "twice" is set when it is there more than once.
static std::string
header_value(const std::string& headers, const char* name, bool* twice = NULL)
{
	std::string value;
	int count = 0;
	size_t start = headers.find("\r\n");
	while (start != std::string::npos) {
		start += 2;
		size_t end = headers.find("\r\n", start);
		if (end == std::string::npos || end == start)
			break;
		std::string line = headers.substr(start, end - start);
		size_t colon = line.find(':');
		if (colon != std::string::npos
			&& lower_case(line.substr(0, colon)) == name) {
			size_t first = line.find_first_not_of(" \t", colon + 1);
			size_t last = line.find_last_not_of(" \t");
			value = first == std::string::npos
				? "" : line.substr(first, last - first + 1);
			count++;
		}
		start = end;
	}
	if (twice != NULL)
		*twice = count > 1;
	return value;
}


static bool
is_local_host(const std::string& host)
{
	std::string name = lower_case(host);
	size_t colon = name.rfind(':');
	if (colon != std::string::npos)
		name = name.substr(0, colon);
	return name == "127.0.0.1" || name == "localhost";
}


static void
serve_connection(int socket, Bridge& bridge)
{
	struct timeval timeout = {15, 0};
	setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
	setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

	std::string data;
	char buffer[16384];
	size_t headerEnd;
	while ((headerEnd = data.find("\r\n\r\n")) == std::string::npos) {
		if (data.size() > kMaxHeaderBytes) {
			send_answer(socket, "431 Request Header Fields Too Large", "");
			return;
		}
		ssize_t bytes = recv(socket, buffer, sizeof(buffer), 0);
		if (bytes < 0 && errno == EINTR)
			continue;
		if (bytes <= 0)
			return;
		data.append(buffer, bytes);
	}
	std::string headers = data.substr(0, headerEnd + 4);
	std::string body = data.substr(headerEnd + 4);
	std::string requestLine = headers.substr(0, headers.find("\r\n"));

	// Everything that decides who is asking comes before the body is read.
	// A web page can make the user's browser send requests here: it has an
	// Origin, and with DNS tricks a foreign Host. Neither gets in.
	if (!is_local_host(header_value(headers, "host"))
		|| headers.find("\r\n") == std::string::npos
		|| !header_value(headers, "origin").empty()) {
		send_answer(socket, "403 Forbidden", "");
		return;
	}
	bool twice = false;
	std::string authorization = header_value(headers, "authorization", &twice);
	static const std::string kBearer = "bearer ";
	if (twice || authorization.size() <= kBearer.size()
		|| lower_case(authorization.substr(0, kBearer.size())) != kBearer
		|| !same_secret(authorization.substr(kBearer.size()), read_token())) {
		send_answer(socket, "401 Unauthorized", "", "",
			"WWW-Authenticate: Bearer\r\n");
		return;
	}

	size_t space = requestLine.find(' ');
	std::string method = requestLine.substr(0, space);
	std::string path = space == std::string::npos
		? "" : requestLine.substr(space + 1);
	path = path.substr(0, path.find(' '));
	if (path != "/mcp") {
		send_answer(socket, "404 Not Found", "");
		return;
	}
	if (method != "POST") {
		send_answer(socket, "405 Method Not Allowed", "", "",
			"Allow: POST\r\n");
		return;
	}

	std::string lengthText = header_value(headers, "content-length", &twice);
	if (twice || lengthText.empty() || lengthText.size() > 9
		|| lengthText.find_first_not_of("0123456789") != std::string::npos
		|| !header_value(headers, "transfer-encoding").empty()) {
		send_answer(socket, "411 Length Required", "");
		return;
	}
	size_t length = strtoul(lengthText.c_str(), NULL, 10);
	if (length > kMaxBodyBytes) {
		send_answer(socket, "413 Content Too Large", "");
		return;
	}
	if (lower_case(header_value(headers, "expect")) == "100-continue"
		&& body.size() < length) {
		send_all(socket, "HTTP/1.1 100 Continue\r\n\r\n");
	}
	while (body.size() < length) {
		ssize_t bytes = recv(socket, buffer, sizeof(buffer), 0);
		if (bytes < 0 && errno == EINTR)
			continue;
		if (bytes <= 0)
			return;
		body.append(buffer, bytes);
	}
	body.resize(length);

	// A command may take minutes, and clients expect a sign of life sooner.
	// A streamed answer can begin before the result is there. Only a call to
	// a tool takes long, and it always has a result.
	bool stream = lower_case(header_value(headers, "accept"))
		.find("text/event-stream") != std::string::npos;
	if (stream) {
		cJSON* request = cJSON_ParseWithLength(body.data(), body.size());
		const cJSON* name = cJSON_GetObjectItemCaseSensitive(request, "method");
		const cJSON* id = cJSON_GetObjectItemCaseSensitive(request, "id");
		stream = cJSON_IsString(name) && id != NULL
			&& strcmp(name->valuestring, "tools/call") == 0;
		cJSON_Delete(request);
	}
	if (stream) {
		if (!send_all(socket, "HTTP/1.1 200 OK\r\n"
				"Content-Type: text/event-stream\r\nCache-Control: no-store\r\n"
				"Connection: close\r\n\r\n: working\n\n")) {
			return;
		}
		send_all(socket, "event: message\ndata: " + bridge.Handle(body)
			+ "\n\n");
		return;
	}

	std::string answer = bridge.Handle(body);
	if (answer.empty())
		send_answer(socket, "202 Accepted", "");
	else
		send_answer(socket, "200 OK", answer);
}


static int
serve()
{
	Settings settings;
	if (!settings.Flag("enabled")) {
		fprintf(stderr, "Renga Bridge is turned off. Turn it on with: "
			"renga_bridge on\n");
		return 1;
	}
	if (read_token().empty() && !create_token()) {
		fprintf(stderr, "renga_bridge: no access token could be made\n");
		return 1;
	}
	int port = atoi(settings.Value("port").c_str());
	if (port < 1024 || port > 65535) {
		fprintf(stderr, "renga_bridge: the port must be from 1024 to 65535\n");
		return 1;
	}

	int listener = socket(AF_INET, SOCK_STREAM, 0);
	int reuse = 1;
	setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
	fcntl(listener, F_SETFD, FD_CLOEXEC);
	struct sockaddr_in address;
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_port = htons(port);
	// This computer only. There is no setting for more: the token would
	// cross the network in the clear.
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (listener < 0
		|| bind(listener, (struct sockaddr*)&address, sizeof(address)) != 0
		|| listen(listener, 16) != 0) {
		fprintf(stderr, "renga_bridge: port %d: %s\n", port, strerror(errno));
		return 1;
	}
	printf("Renga Bridge is ready at http://127.0.0.1:%d/mcp\n", port);
	fflush(stdout);

	// Lives as long as the process: threads may still use it at the end.
	Bridge* bridge = new Bridge;
	while (true) {
		int client = accept(listener, NULL, NULL);
		if (client < 0) {
			if (errno != EINTR)
				usleep(100000);
			continue;
		}
		fcntl(client, F_SETFD, FD_CLOEXEC);
		if (sConnections >= kMaxConnections) {
			close(client);
			continue;
		}
		sConnections++;
		try {
			std::thread([client, bridge] {
				try {
					serve_connection(client, *bridge);
				} catch (const std::exception& exception) {
					fprintf(stderr, "renga_bridge: %s\n", exception.what());
				}
				shutdown(client, SHUT_WR);
				close(client);
				sConnections--;
			}).detach();
		} catch (const std::exception&) {
			close(client);
			sConnections--;
		}
	}
}


// #pragma mark - standard input and output


static int
serve_stdio()
{
	Bridge bridge;
	std::string pending;
	char buffer[16384];
	while (true) {
		ssize_t bytes = read(STDIN_FILENO, buffer, sizeof(buffer));
		if (bytes < 0 && errno == EINTR)
			continue;
		if (bytes <= 0)
			return 0;
		pending.append(buffer, bytes);
		size_t end;
		while ((end = pending.find('\n')) != std::string::npos) {
			std::string line = pending.substr(0, end);
			pending.erase(0, end + 1);
			if (line.find_first_not_of(" \t\r") == std::string::npos)
				continue;
			std::string answer = bridge.Handle(line);
			if (answer.empty())
				continue;
			answer += "\n";
			if (fwrite(answer.data(), 1, answer.size(), stdout)
					!= answer.size() || fflush(stdout) != 0) {
				return 1;
			}
		}
		if (pending.size() > kMaxBodyBytes) {
			fprintf(stderr, "renga_bridge: message too long\n");
			return 1;
		}
	}
}


// #pragma mark - command line


// Started by a Linux program under Renguin, the bridge gets that program's
// environment. Native programs it runs need Renga's own: with the Linux PATH
// most of them would not be found.
static void
use_native_environment()
{
#ifdef __HAIKU__
	setenv("PATH", "/boot/home/config/non-packaged/bin:/boot/home/config/bin:"
		"/boot/system/non-packaged/bin:/boot/system/bin:/boot/system/apps:"
		"/boot/system/preferences", 1);
	for (const char* name : {"LD_LIBRARY_PATH", "LD_PRELOAD", "SHELL"})
		unsetenv(name);
#endif
}


static int
usage(FILE* out)
{
	fprintf(out, "Usage: renga_bridge <command>\n"
		"Lets an AI assistant such as Claude Code work with Renga itself.\n"
		"Everything is off until you turn it on.\n\n"
		"  on | off                 turn the bridge on or off\n"
		"  allow <ability>          logs, commands or screenshots\n"
		"  deny <ability>           take an ability away again\n"
		"  status                   show the switches\n"
		"  serve                    accept connections from this computer\n"
		"  stdio                    talk over standard input and output\n"
		"  connect                  show how to add it to Claude Code\n"
		"  new-token                replace the access token\n"
		"  log                      show what the assistant has done\n\n"
		"\"commands\" gives the assistant your full rights on this computer,\n"
		"including the disks. The other two only let it look.\n");
	return out == stdout ? 0 : 2;
}


static int
save(const Settings& settings)
{
	if (settings.Save())
		return 0;
	fprintf(stderr, "renga_bridge: the settings could not be saved: %s\n",
		strerror(errno));
	return 1;
}


int
main(int argc, char** argv)
{
	signal(SIGPIPE, SIG_IGN);
	use_native_environment();

	std::string command = argc > 1 ? argv[1] : "";
	std::string argument = argc > 2 ? argv[2] : "";
	Settings settings;

	if (command == "-h" || command == "--help" || command == "help")
		return usage(stdout);

	if ((command == "on" || command == "off") && argc == 2) {
		settings.Set("enabled", command);
		return save(settings);
	}
	if ((command == "allow" || command == "deny") && argc == 3) {
		if (argument != "logs" && argument != "commands"
			&& argument != "screenshots") {
			return usage(stderr);
		}
		settings.Set(("allow_" + argument).c_str(),
			command == "allow" ? "on" : "off");
		if (save(settings) != 0)
			return 1;
		if (command == "allow" && argument == "commands") {
			printf("The assistant can now run any command with your full "
				"rights.\n");
		}
		return 0;
	}
	if (command == "status" && argc == 2) {
		printf("bridge       %s\nlogs         %s\ncommands     %s\n"
			"screenshots  %s\n", settings.Value("enabled").c_str(),
			settings.Value("allow_logs").c_str(),
			settings.Value("allow_commands").c_str(),
			settings.Value("allow_screenshots").c_str());
		return 0;
	}
	if (command == "serve" && argc == 2)
		return serve();
	if (command == "stdio" && argc == 2)
		return serve_stdio();
	if (command == "connect" && argc == 2) {
		if (read_token().empty() && !create_token()) {
			fprintf(stderr, "renga_bridge: no access token could be made\n");
			return 1;
		}
		printf("Run one of these once where Claude Code is installed.\n\n"
			"On this computer, in the Linux shell:\n\n"
			"claude mcp add --scope user renga -- "
				"/boot/system/bin/renga_bridge stdio\n\n"
			"For a client that cannot start native programs, with "
			"\"renga_bridge serve\" running.\nIt contains your access token, "
			"so do not share it:\n\n"
			"claude mcp add --scope user --transport http renga "
			"http://127.0.0.1:%s/mcp \\\n"
			"  --header \"Authorization: Bearer %s\"\n",
			settings.Value("port").c_str(), read_token().c_str());
		return 0;
	}
	if (command == "new-token" && argc == 2)
		return create_token() ? 0 : 1;
	if (command == "log" && argc == 2) {
		std::string log;
		if (!read_file(Settings::PathFor("audit.log"), 64 * 1024, log))
			printf("Nothing yet.\n");
		else
			fputs(valid_utf8(log).c_str(), stdout);
		return 0;
	}
	return usage(stderr);
}

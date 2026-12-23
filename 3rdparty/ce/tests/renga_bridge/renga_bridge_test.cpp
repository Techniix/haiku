/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	renga_bridge on Renga itself. What does not depend on the system (the
	protocol, damaged requests, long output) is covered on the build host by
	src/bin/renga_bridge/tests/bridge_test.py; this suite checks what does:
	the boot ID in shared memory, native programs, process groups and
	timeouts, the loopback socket, the real syslog and Screenshot.

	A reset is simulated here by ending the server and removing the shared
	memory object that lives as long as a boot.
*/


#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>

#include <OS.h>
#include <syslog.h>


#define SUITE "renga_bridge"

static const char* kBridge = "/boot/system/non-packaged/bin/renga_bridge";
static const char* kHome = "/tmp/renga_bridge_test";
static const int kPort = 7717;

static int sFailures = 0;
static pid_t sServer = -1;
static std::string sToken;


static void
report(const char* name, bool pass, const std::string& detail)
{
	std::string line = detail.substr(0, 300);
	for (char& c : line) {
		if (c == '\n' || c == '\r')
			c = ' ';
	}
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		line.c_str());
	fflush(stdout);
	if (!pass)
		sFailures++;
}


static bool
has(const std::string& text, const char* part)
{
	return text.find(part) != std::string::npos;
}


static std::string
shell(const std::string& command)
{
	std::string output;
	FILE* pipe = popen((command + " 2>&1").c_str(), "r");
	if (pipe == NULL)
		return strerror(errno);
	char buffer[4096];
	size_t bytes;
	while ((bytes = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
		output.append(buffer, bytes);
	pclose(pipe);
	return output;
}


static std::string
bridge(const std::string& arguments)
{
	return shell(std::string(kBridge) + " " + arguments);
}


static int
connect_to(in_addr_t address)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in to;
	memset(&to, 0, sizeof(to));
	to.sin_family = AF_INET;
	to.sin_port = htons(kPort);
	to.sin_addr.s_addr = address;
	if (connect(fd, (struct sockaddr*)&to, sizeof(to)) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}


static bool
start_server()
{
	sServer = fork();
	if (sServer == 0) {
		execl(kBridge, "renga_bridge", "serve", (char*)NULL);
		_exit(127);
	}
	for (int i = 0; i < 100; i++) {
		int fd = connect_to(htonl(INADDR_LOOPBACK));
		if (fd >= 0) {
			close(fd);
			char token[80] = {};
			std::string path = std::string(kHome)
				+ "/config/settings/renga_bridge/token";
			FILE* file = fopen(path.c_str(), "r");
			if (file != NULL) {
				if (fgets(token, sizeof(token), file) == NULL)
					token[0] = '\0';
				fclose(file);
			}
			token[strcspn(token, "\n")] = '\0';
			sToken = token;
			return true;
		}
		snooze(100000);
	}
	return false;
}


static bool
stop_server()
{
	bool alive = waitpid(sServer, NULL, WNOHANG) == 0;
	if (alive) {
		kill(sServer, SIGKILL);
		waitpid(sServer, NULL, 0);
	}
	sServer = -1;
	return alive;
}


static std::string
request(const std::string& body, const std::string& token,
	const char* extra = "")
{
	int fd = connect_to(htonl(INADDR_LOOPBACK));
	if (fd < 0)
		return std::string("no connection: ") + strerror(errno);
	std::string data = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\n"
		"Authorization: Bearer " + token + "\r\nContent-Length: "
		+ std::to_string(body.size()) + "\r\n" + extra + "\r\n" + body;
	send(fd, data.data(), data.size(), 0);
	std::string answer;
	char buffer[16384];
	ssize_t bytes;
	while ((bytes = recv(fd, buffer, sizeof(buffer), 0)) > 0)
		answer.append(buffer, bytes);
	close(fd);
	return answer;
}


static std::string
call(const char* tool, const std::string& arguments = "{}")
{
	return request(std::string("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":"
		"\"tools/call\",\"params\":{\"name\":\"") + tool
		+ "\",\"arguments\":" + arguments + "}}", sToken);
}


static std::string
detail(const std::string& answer)
{
	size_t body = answer.find("\r\n\r\n");
	return body == std::string::npos ? answer : answer.substr(body + 4);
}


static int
teams_with(const char* argument)
{
	int count = 0;
	int32 cookie = 0;
	team_info info;
	while (get_next_team_info(&cookie, &info) == B_OK) {
		if (strstr(info.args, argument) != NULL)
			count++;
	}
	return count;
}


static in_addr_t
outside_address()
{
	in_addr_t found = 0;
	struct ifaddrs* list;
	if (getifaddrs(&list) != 0)
		return 0;
	for (struct ifaddrs* entry = list; entry != NULL;
			entry = entry->ifa_next) {
		if (entry->ifa_addr == NULL || entry->ifa_addr->sa_family != AF_INET)
			continue;
		in_addr_t address
			= ((struct sockaddr_in*)entry->ifa_addr)->sin_addr.s_addr;
		if (address != 0 && address != htonl(INADDR_LOOPBACK))
			found = address;
	}
	freeifaddrs(list);
	return found;
}


static void
forget_boot()
{
	shm_unlink(("/renga_bridge_boot_" + std::to_string(getuid())).c_str());
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	shell(std::string("rm -rf ") + kHome);
	mkdir(kHome, 0755);
	setenv("HOME", kHome, 1);
	forget_boot();

	std::string text = bridge("status");
	report("off_by_default", has(text, "bridge       off")
		&& !has(text, " on"), text);
	text = bridge("serve");
	report("serve_refused_when_off", has(text, "turned off"), text);

	bridge("on");
	bool started = start_server();
	report("serve", started && sToken.size() == 64,
		"token of " + std::to_string(sToken.size()) + " characters");
	if (!started) {
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}

	text = call("run_command", "{\"command\":\"uname\"}");
	report("commands_off", has(text, "not allowed"), detail(text));
	text = request("{}", std::string(64, '0'));
	report("wrong_token", has(text, "HTTP/1.1 401"), text);
	text = request("{}", sToken, "Origin: http://localhost\r\n");
	report("web_page", has(text, "HTTP/1.1 403"), text);

	bridge("allow commands");
	bridge("allow logs");
	bridge("allow screenshots");

	text = call("run_command", "{\"command\":\"uname\"}");
	report("native_command", has(text, "exit code 0\\nHaiku"), detail(text));

	// as when a Linux program under Renguin starts it
	text = shell(std::string("echo '{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":"
		"\"tools/call\",\"params\":{\"name\":\"run_command\",\"arguments\":"
		"{\"command\":\"listdev > /dev/null; echo ended $?\"}}}' | "
		"PATH=/usr/sbin:/usr/bin ") + kBridge + " stdio");
	report("linux_environment", has(text, "ended 0"), text);

	// The whole group ends, not only the shell.
	pid_t probe = fork();
	if (probe == 0) {
		execl("/bin/sleep", "sleep", "98765", (char*)NULL);
		_exit(127);
	}
	snooze(500000);
	int seen = teams_with("98765");
	kill(probe, SIGKILL);
	waitpid(probe, NULL, 0);
	bigtime_t begun = system_time();
	text = call("run_command", "{\"timeout\":2,\"command\":\"/bin/sleep 98765 & "
		"/bin/sleep 98765; true\"}");
	bigtime_t took = system_time() - begun;
	snooze(500000);
	int left = teams_with("98765");
	report("timeout", has(text, "timeout") && took < 15000000 && seen == 1
			&& left == 0,
		std::to_string(took / 1000) + " ms, " + std::to_string(left)
			+ " programs left over, probe seen " + std::to_string(seen)
			+ " times");

	text = request("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\","
		"\"params\":{\"name\":\"run_command\",\"arguments\":{\"command\":"
		"\"echo streamed\"}}}", sToken, "Accept: text/event-stream\r\n");
	report("stream", has(text, "text/event-stream") && has(text, "data: {")
		&& has(text, "streamed"), detail(text));

	// logs: the real syslog, with a line only this run can have written
	std::string marker = "bridgetest" + std::to_string(system_time());
	openlog("renga_bridge_test", 0, LOG_USER);
	syslog(LOG_ERR, "%s", marker.c_str());
	bool found = false;
	for (int i = 0; i < 50 && !found; i++) {
		snooze(200000);
		text = call("read_log", "{\"contains\":\"" + marker + "\"}");
		found = has(detail(text), marker.c_str());
	}
	report("read_log", found, detail(text));
	text = call("system_info");
	report("system_info", has(text, "Haiku") && has(text, "\"isError\":false"),
		detail(text));
	text = call("crash_reports");
	report("crash_reports", has(text, "\"isError\":false"), detail(text));

	// Only a session with a desktop has something to photograph.
	text = call("screenshot");
	report("screenshot", has(text, "\"mimeType\":\"image/png\"")
		|| (has(text, "\"isError\":true")
			&& access("/boot/system/bin/screenshot", X_OK) != 0),
		detail(text));

	// the crash record
	text = call("run_command",
		"{\"command\":\"true\",\"risky_step\":\"harmless\"}");
	report("risky_step", has(text, "exit code 0"), detail(text));
	text = call("journal_begin", "{\"step\":\"thinking\"}");
	bool alive = stop_server();
	start_server();
	std::string status = call("bridge_status");
	report("restart_is_not_a_reset", alive
		&& has(status, "No step was interrupted") && has(status, "thinking"),
		detail(status));

	text = call("journal_begin", "{\"step\":\"gpu-hang\",\"note\":\"BAR1\"}");
	alive = stop_server();
	forget_boot();
	start_server();
	status = call("bridge_status");
	report("reset_names_the_step", alive && has(status, "gpu-hang")
		&& has(status, "BAR1") && !has(status, "harmless"), detail(status));

	// Nothing but this computer's own address is listened on.
	in_addr_t other = outside_address();
	if (other != 0) {
		int fd = connect_to(other);
		struct in_addr address = {other};
		report("only_this_computer", fd < 0, inet_ntoa(address));
		if (fd >= 0)
			close(fd);
	} else
		printf("CE-INFO %s: no network address, the outside is not tried\n",
			SUITE);

	alive = stop_server();
	report("server_survived", alive, "running until the end");
	text = bridge("log");
	report("audit_log", has(text, "REFUSED run_command")
		&& has(text, "journal_begin"), text);

	shell(std::string("rm -rf ") + kHome);
	forget_boot();
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures > 0 ? 1 : 0;
}

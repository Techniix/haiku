/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test that kernel output reaches /var/log/syslog as whole lines.

	The kernel's syslog sender hands the syslog daemon whatever is in its
	ring buffer, at most one message (about 8 KiB) at a time, and the daemon
	starts a new "KERN:" line for every message. Before the fix a line that
	straddled two messages was cut in two, the second half behind a new
	header, so a grep for the whole line failed (seen as a flaky
	driver_choice.syslog_module_disabled in an --smp 2 sweep, 2026-12-15:
	the line was whole on the serial port and broken in the syslog).

	whole_lines: one burst of long, numbered lines through
	_kern_debug_output() (which itself writes in 511-byte pieces, so the
	sender sees part lines); every line must be found whole, once.
	part_line_sent: output without a final newline is still written to the
	syslog after the sender's timeout instead of being held for ever.

	Output format: see 3rdparty/ce/README.md.
*/


#include <OS.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <string>
#include <vector>


#define SUITE "syslog_lines"


// libroot's system call stub (private headers/private/system/syscalls.h).
extern "C" void _kern_debug_output(const char* message);


static const int kLines = 200;
static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[300];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);

	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


/*!	All syslog lines that contain \a tag, from the old file and the current
	one.
*/
static std::vector<std::string>
syslog_lines_with(const char* tag)
{
	std::vector<std::string> lines;
	const char* files[] = { "/boot/system/var/log/syslog.old",
		"/boot/system/var/log/syslog" };
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		FILE* file = fopen(files[i], "r");
		if (file == NULL)
			continue;
		char line[2048];
		while (fgets(line, sizeof(line), file) != NULL) {
			if (strstr(line, tag) != NULL)
				lines.push_back(line);
		}
		fclose(file);
	}
	return lines;
}


static std::string
payload(const char* tag, int index)
{
	// About 200 bytes, so that 511-byte pieces and 8 KiB messages both end
	// inside lines.
	char line[256];
	snprintf(line, sizeof(line), "%s %03d ", tag, index);
	std::string text = line;
	while (text.size() < 190)
		text += (char)('a' + (text.size() + index) % 26);
	text += " end";
	return text;
}


static void
test_whole_lines()
{
	char tag[64];
	snprintf(tag, sizeof(tag), "ce-syslog-lines-%" B_PRId32, getpid());

	std::string burst;
	for (int i = 0; i < kLines; i++)
		burst += payload(tag, i) + "\n";
	_kern_debug_output(burst.c_str());

	// The daemon writes a moment later.
	int whole = 0;
	int broken = 0;
	for (int attempt = 0; attempt < 100; attempt++) {
		std::vector<std::string> lines = syslog_lines_with(tag);
		whole = 0;
		broken = 0;
		std::vector<int> seen(kLines, 0);
		for (size_t i = 0; i < lines.size(); i++) {
			const char* start = strstr(lines[i].c_str(), tag);
			int index = -1;
			if (sscanf(start + strlen(tag), " %d", &index) == 1
				&& index >= 0 && index < kLines
				&& strstr(lines[i].c_str(), payload(tag, index).c_str())
					!= NULL) {
				seen[index]++;
			} else
				broken++;
		}
		for (int i = 0; i < kLines; i++) {
			if (seen[i] == 1)
				whole++;
		}
		if (whole == kLines || broken > 0)
			break;
		snooze(100000);
	}

	report("whole_lines", whole == kLines && broken == 0,
		"%d of %d lines whole in the syslog, %d broken", whole, kLines,
		broken);
}


static void
test_part_line_sent()
{
	char tag[64];
	snprintf(tag, sizeof(tag), "ce-syslog-part-%" B_PRId32, getpid());
	std::string text = std::string(tag) + " without a newline";
	_kern_debug_output(text.c_str());

	// The sender's timeout is 5 s; allow two.
	bool found = false;
	for (int attempt = 0; attempt < 120 && !found; attempt++) {
		found = !syslog_lines_with(tag).empty();
		if (!found)
			snooze(100000);
	}
	// End the line for whatever is printed next.
	_kern_debug_output("\n");

	report("part_line_sent", found,
		"output without a newline %s within 12 s",
		found ? "reached the syslog" : "did NOT reach the syslog");
}


int
main()
{
	printf("CE-SUITE " SUITE " START\n");
	fflush(stdout);

	test_whole_lines();
	test_part_line_sent();

	printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
	return sFailures == 0 ? 0 : 1;
}

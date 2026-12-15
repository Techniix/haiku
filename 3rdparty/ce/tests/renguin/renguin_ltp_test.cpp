/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test: a pinned subset of the Linux Test Project's system call
	tests under Renguin (batch 19, R19; docs/design/renguin-completion.md:
	"LTP's syscall tests as the measure", the pass count recorded and never
	lower than the last batch).

	root/build-ltp-tests.sh builds the tests named in root/ltp.list (LTP's
	release pinned in root/ltp.pins, static against Alpine's musl) into
	renga-* harness images only (LTP is GPL-2.0-or-later; those images are
	never distributed), in kLtpDir. Each test is started like any program
	(the kernel's personality hook hands it to Renguin), one at a time, in
	its own process group, with its output in a log under kLogDir, and is
	classified by LTP's exit status: 0 passed, 32 (TCONF only) skipped, any
	other status, a signal or the time limit failed. One CE-INFO line per
	test (the failures with LTP's TFAIL/TBROK lines), then:

	  subset   at least kLtpPassed of the subset passed (the count of the
	           last batch; raise it when more pass, never lower it)

	A test that has not finished after kTestSeconds is killed (the tests
	have their own limit of 30 s and more, LTP_TIMEOUT_MUL below); no test
	starts after kBudgetSeconds, so that the program stays inside the
	runner's watchdog (guest/runner.sh, 1200 s): those not run count as
	failed. Minimum images have no LTP: one CE-INFO line and no checks.
*/

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <OS.h>

#include <string>
#include <vector>


#define SUITE "renguin_ltp"

static const char* kLtpDir = "/boot/system/non-packaged/data/renguin-ltp/ltp";
static const char* kLogDir = "/tmp/renguin-ltp";
// only Renga images (HAIKU_RENGA_IMAGE) have it, and the tests with it
static const char* kRengaImageMarker
	= "/boot/system/settings/package-repositories/Renga";

// The number of tests of ltp.list that pass, as of the last batch: 205
// since R19 (runs 20261214-035240 and -040155), 213 since batch 20 piece 1
// (run 20261214-093436, with connect01 failing as it does from run to run),
// 215 since piece 2 (run 20261214-105418, of 378: execve01_child left the
// list), 218 since piece 3 (run 20261214-113251), 224 since piece 4 (run
// 20261214-123437), 226 since piece 5 (run 20261214-135158, connect01's
// cause fixed), 227 since piece 6 (run 20261214-143833), 229 since piece 7
// (run 20261214-154011), 231 since piece 8 (run 20261214-163751), 233 since
// piece 9 (run 20261214-175005), 235 since piece 10 (run 20261214-184157),
// 243 since piece 11 (run 20261214-194824;
// root/ltp-known-failures.txt lists the others with LTP's reasons). Raise it
// when more pass.
static const int kLtpPassed = 243;
static const bigtime_t kTestSeconds = 90;
static const bigtime_t kBudgetSeconds = 1000;

static const char* kSyslog = "/boot/system/var/log/syslog";

static int sFailures = 0;


//! The syslog's size, to print what a test added to it.
static off_t
syslog_size()
{
	struct stat st;
	return stat(kSyslog, &st) == 0 ? st.st_size : 0;
}


//! The syslog lines written since \a from (at most 25), as CE-INFO lines:
//! why Renguin or the kernel ended a test with a signal.
static void
print_syslog_since(off_t from, const std::string& test)
{
	FILE* file = fopen(kSyslog, "r");
	if (file == NULL)
		return;
	if (fseeko(file, from, SEEK_SET) != 0) {
		fclose(file);
		return;
	}
	char line[400];
	int count = 0;
	while (fgets(line, sizeof(line), file) != NULL && count < 25) {
		line[strcspn(line, "\r\n")] = '\0';
		// the harness copies this program's own output into the syslog
		if (strstr(line, "CE-INFO") != NULL || strstr(line, "CE-TEST") != NULL)
			continue;
		printf("CE-INFO %s: syslog after %s: %s\n", SUITE, test.c_str(),
			line);
		count++;
	}
	fflush(stdout);
	fclose(file);
}


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[700];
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


//! The lines of a test's log that say why it failed (at most three), or,
//! with \a skipped, why it was skipped (TCONF; batch 20).
static std::string
failure_lines(const std::string& log, bool skipped = false)
{
	FILE* file = fopen(log.c_str(), "r");
	if (file == NULL)
		return "no log";
	std::string lines;
	int count = 0;
	char line[512];
	while (fgets(line, sizeof(line), file) != NULL && count < 3) {
		if (skipped ? strstr(line, "TCONF") == NULL
				: strstr(line, "TFAIL") == NULL && strstr(line, "TBROK") == NULL)
			continue;
		size_t length = strlen(line);
		while (length > 0 && (line[length - 1] == '\n'
				|| line[length - 1] == '\r'))
			line[--length] = '\0';
		if (!lines.empty())
			lines += " | ";
		lines += line;
		count++;
	}
	fclose(file);
	return lines.empty()
		? (skipped ? "no TCONF line" : "no TFAIL or TBROK line") : lines;
}


enum Result { kPassed, kSkipped, kFailed };


static Result
run_test(const std::string& test, std::string& detail, int& signal)
{
	std::string name = test.substr(test.rfind('/') + 1);
	std::string program = std::string(kLtpDir) + "/" + name;
	std::string log = std::string(kLogDir) + "/" + name + ".log";
	if (access(program.c_str(), X_OK) != 0) {
		detail = "not in the image";
		return kFailed;
	}

	bigtime_t start = system_time();
	pid_t child = fork();
	if (child < 0) {
		detail = std::string("fork: ") + strerror(errno);
		return kFailed;
	}
	if (child == 0) {
		setpgid(0, 0);
		int fd = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			dup2(fd, STDOUT_FILENO);
			dup2(fd, STDERR_FILENO);
			close(fd);
		}
		int null = open("/dev/null", O_RDONLY);
		if (null >= 0)
			dup2(null, STDIN_FILENO);
		// the helper programs (execve_child, ...) are found on PATH
		std::string path = std::string(kLtpDir) + ":/usr/bin:/bin";
		setenv("PATH", path.c_str(), 1);
		setenv("TMPDIR", "/tmp", 1);
		setenv("LTP_TIMEOUT_MUL", "2", 1);
		setenv("LTP_COLORIZE_OUTPUT", "0", 1);
		// batch 20: LTP copies a test's resource files (execveat_child,
		// execveat_errno) from the directory it started in
		if (chdir(kLtpDir) != 0)
			_exit(126);
		execl(program.c_str(), name.c_str(), (char*)NULL);
		_exit(127);
	}
	setpgid(child, child);

	int status = 0;
	bool killed = false;
	for (;;) {
		pid_t done = waitpid(child, &status, WNOHANG);
		if (done == child)
			break;
		if (done < 0 && errno != EINTR) {
			detail = std::string("waitpid: ") + strerror(errno);
			return kFailed;
		}
		if (!killed && system_time() - start > kTestSeconds * 1000000) {
			kill(-child, SIGKILL);
			kill(child, SIGKILL);
			killed = true;
		}
		snooze(20000);
	}
	// what the test left running in its group
	kill(-child, SIGKILL);

	char timing[64];
	snprintf(timing, sizeof(timing), "%.1f s",
		(system_time() - start) / 1000000.0);
	if (killed) {
		detail = std::string(timing) + ", killed after the time limit: "
			+ failure_lines(log);
		return kFailed;
	}
	if (WIFSIGNALED(status)) {
		signal = WTERMSIG(status);
		char text[64];
		snprintf(text, sizeof(text), ", signal %d: ", WTERMSIG(status));
		detail = timing + std::string(text) + failure_lines(log);
		return kFailed;
	}
	int code = WEXITSTATUS(status);
	if (code == 0) {
		detail = timing;
		return kPassed;
	}
	if (code == 32) {
		detail = timing + std::string(": ") + failure_lines(log, true);
		return kSkipped;
	}
	char text[64];
	snprintf(text, sizeof(text), ", exit %d: ", code);
	detail = timing + std::string(text) + failure_lines(log);
	return kFailed;
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	std::string listPath = std::string(kLtpDir) + "/ltp.list";
	FILE* list = fopen(listPath.c_str(), "r");
	if (list == NULL) {
		if (access(kRengaImageMarker, F_OK) == 0) {
			report("subset", false, "a Renga image without the LTP tests "
				"(no %s)", listPath.c_str());
		} else {
			printf("CE-INFO %s: a minimum image: no LTP tests (renga-* "
				"images only); renguin_ltp.subset not checked\n", SUITE);
		}
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return sFailures == 0 ? 0 : 1;
	}

	std::vector<std::string> tests;
	char line[256];
	while (fgets(line, sizeof(line), list) != NULL) {
		size_t length = strcspn(line, "\r\n");
		line[length] = '\0';
		if (length == 0 || line[0] == '#')
			continue;
		tests.push_back(line);
	}
	fclose(list);

	mkdir(kLogDir, 0755);
	// the syslog is shown for the first test each signal ended
	bool signalShown[64] = {};
	int passed = 0, failed = 0, skipped = 0, notRun = 0;
	bigtime_t start = system_time();
	for (size_t i = 0; i < tests.size(); i++) {
		if (system_time() - start > kBudgetSeconds * 1000000) {
			notRun++;
			failed++;
			printf("CE-INFO %s: NOTRUN %s (past %d s)\n", SUITE,
				tests[i].c_str(), (int)kBudgetSeconds);
			continue;
		}
		std::string detail;
		off_t syslogStart = syslog_size();
		int signal = 0;
		Result result = run_test(tests[i], detail, signal);
		const char* word = result == kPassed ? "PASS"
			: result == kSkipped ? "SKIP" : "FAIL";
		if (result == kPassed)
			passed++;
		else if (result == kSkipped)
			skipped++;
		else
			failed++;
		printf("CE-INFO %s: %s %s %s\n", SUITE, word, tests[i].c_str(),
			detail.c_str());
		fflush(stdout);
		if (signal > 0 && signal < 64 && !signalShown[signal]) {
			signalShown[signal] = true;
			print_syslog_since(syslogStart, tests[i]);
		}
	}

	report("subset", passed >= kLtpPassed,
		"%d of %d passed (at least %d), %d failed (%d not run), %d skipped "
		"(TCONF), %.0f s", passed, (int)tests.size(), kLtpPassed, failed,
		notRun, skipped, (system_time() - start) / 1000000.0);

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

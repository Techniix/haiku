/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * libseccomp's own "live" tests (batch 17, R1c; docs/design/renguin-
 * security-model.md section 8): the runner. Static glibc program, run by
 * renguin_test in the directory root/build-libseccomp-tests.sh made (the
 * tests of libseccomp's release, built against Debian's libseccomp.a).
 *
 *   libseccomp-live [directory]
 *
 * What libseccomp's tests/regression script does for "test type: live"
 * (run_test_live(), libseccomp 2.6.0), without bash, which the default
 * Linux root does not have: every line "<test> <API level> <action>" of a
 * *.tests file of that type is run as "./<test> <action>" when the
 * runtime API level (tools/scmp_api_level) is at least the line's, and
 * passes when the exit status is the one the script wants on x86-64:
 * KILL and KILL_PROCESS 159 (128 + SIGSYS), ALLOW 160, TRAP 161, ERRNO 163,
 * LOG 164 (TRACE is an error, as in the script). A line with too high an
 * API level is skipped, as there. One line per failed or skipped test, then
 *   libseccomp live: api <n>, <passed> passed, <failed> failed,
 *   <skipped> skipped
 * Its exit status is 0 when nothing failed. libseccomp's "bpf-sim" tests
 * check its filter generator against its own simulator and involve no
 * kernel; they are not run here.
 */

#define _GNU_SOURCE
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>


static int
api_level(void)
{
	FILE* pipe = popen("./scmp_api_level", "r");
	if (pipe == NULL)
		return -1;
	int level = -1;
	if (fscanf(pipe, "%d", &level) != 1)
		level = -1;
	pclose(pipe);
	return level;
}


//! The regression script's $? for "./<test> <action>": 128 + a signal
static int
run_test(const char* test, const char* action)
{
	char path[300];
	snprintf(path, sizeof(path), "./%s", test);
	fflush(stdout);
	pid_t pid = fork();
	if (pid < 0)
		return -1;
	if (pid == 0) {
		char* arguments[] = { path, (char*)action, NULL };
		execv(path, arguments);
		_exit(127);
	}
	int status;
	if (waitpid(pid, &status, 0) != pid)
		return -1;
	if (WIFSIGNALED(status))
		return 128 + WTERMSIG(status);
	return WEXITSTATUS(status);
}


static int
wanted(const char* action)
{
	if (strcmp(action, "KILL_PROCESS") == 0 || strcmp(action, "KILL") == 0)
		return 159;
	if (strcmp(action, "ALLOW") == 0)
		return 160;
	if (strcmp(action, "TRAP") == 0)
		return 161;
	if (strcmp(action, "ERRNO") == 0)
		return 163;
	if (strcmp(action, "LOG") == 0)
		return 164;
	return -1;
}


static int
compare_names(const struct dirent** a, const struct dirent** b)
{
	return strcmp((*a)->d_name, (*b)->d_name);
}


static int
is_tests_file(const struct dirent* entry)
{
	size_t length = strlen(entry->d_name);
	return length > 6 && strcmp(entry->d_name + length - 6, ".tests") == 0;
}


int
main(int argc, char** argv)
{
	if (argc > 1 && chdir(argv[1]) != 0) {
		perror(argv[1]);
		return 2;
	}
	int level = api_level();
	if (level < 1) {
		printf("libseccomp live: no API level (scmp_api_level)\n");
		return 2;
	}

	struct dirent** files;
	int count = scandir(".", &files, is_tests_file, compare_names);
	if (count < 0) {
		perror("scandir");
		return 2;
	}
	int passed = 0, failed = 0, skipped = 0;
	for (int i = 0; i < count; i++) {
		FILE* file = fopen(files[i]->d_name, "r");
		if (file == NULL) {
			printf("FAIL %s: cannot open\n", files[i]->d_name);
			failed++;
			continue;
		}
		char line[512];
		int live = 0;
		while (fgets(line, sizeof(line), file) != NULL) {
			if (strncmp(line, "test type:", 10) == 0) {
				live = strstr(line, "live") != NULL;
				continue;
			}
			if (!live || line[0] == '#')
				continue;
			char test[256], action[64];
			int api;
			if (sscanf(line, "%255s %d %63s", test, &api, action) != 3)
				continue;
			if (api > level) {
				printf("SKIP %s %s (API level %d, the system's %d)\n", test,
					action, api, level);
				skipped++;
				continue;
			}
			int want = wanted(action);
			int rc = run_test(test, action);
			if (want >= 0 && rc == want)
				passed++;
			else {
				printf("FAIL %s %s: rc=%d (want %d)\n", test, action, rc,
					want);
				failed++;
			}
		}
		fclose(file);
		free(files[i]);
	}
	free(files);
	printf("libseccomp live: api %d, %d passed, %d failed, %d skipped\n",
		level, passed, failed, skipped);
	return failed != 0;
}

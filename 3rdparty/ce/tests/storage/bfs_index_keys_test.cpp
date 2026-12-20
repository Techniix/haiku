/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	BFS index keys of the wrong size (relay M-22 a: upstream Haiku
	78ec2c46f2 and 3f0168315b, found through RenkuOS #715; the checkfs part
	of RenkuOS 39a0bfc699 ported). On a scratch volume, since the old code
	leaves broken index entries behind:

	  bfs_index_keys.key_size  bfs_index_key_size_test (from RenkuOS
	                    39a0bfc699, built as bfs_index_key_size_check): an
	                    int64 index given 4-byte values and an int64 value
	                    overwritten by an int32 one; queries return each file
	                    once, before and after the inodes are reused, and the
	                    syslog has no "Could not find value in index" (before:
	                    the short keys stayed in the tree and the query
	                    returned files twice)
	  bfs_index_keys.checkfs  checkfs --check-only on the volume afterwards
	                    finds nothing to repair, its index trees included
	  bfs_index_keys.cleanup  the volume unmounted and the image removed,
	                    /boot has its space back for the tests after it
*/


#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <OS.h>
#include <fs_info.h>
#include <String.h>


#define SUITE "bfs_index_keys"

static const char* kImage = "/boot/home/bfs-index-keys-test.img";
static const char* kMountPoint = "/boot/home/bfs-index-keys-test-mnt";
static const off_t kImageSize = 16 * 1024 * 1024;

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[512];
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


static int
run(const char* format, ...)
{
	char command[512];
	va_list args;
	va_start(args, format);
	vsnprintf(command, sizeof(command), format, args);
	va_end(args);
	int status = system(command);
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}


//!	Runs \a command; its output, on one line, and its exit code.
static int
capture(const char* command, BString& output)
{
	FILE* pipe = popen(command, "r");
	if (pipe != NULL) {
		char buffer[1024];
		size_t bytes;
		while ((bytes = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
			output.Append(buffer, bytes);
	}
	int status = pipe != NULL ? pclose(pipe) : -1;
	output.ReplaceAll('\n', ' ');
	output.Trim();
	return status >= 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}


static BString
shown(const BString& output)
{
	if (output.Length() <= 300)
		return output;
	BString end;
	output.CopyInto(end, output.Length() - 300, 300);
	return BString("...") << end;
}


//!	The free space of /boot in MiB (-1: unknown).
static long long
boot_free_mib()
{
	fs_info info;
	if (fs_stat_dev(dev_for_path("/boot"), &info) != 0)
		return -1;
	return (long long)(info.free_blocks * info.block_size / (1024 * 1024));
}


//!	Retries for up to 5 s: right after a mount something may still hold
//!	the volume's root for a moment ("inode ... is still referenced").
static bool
unmount_image()
{
	for (int i = 0; i < 25; i++) {
		if (run("unmount '%s' > /dev/null 2>&1", kMountPoint) == 0)
			return true;
		snooze(200000);
	}
	return false;
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);

	run("unmount '%s' > /dev/null 2>&1", kMountPoint);
	unlink(kImage);
	long long freeBefore = boot_free_mib();
	mkdir(kMountPoint, 0755);
	int fd = open(kImage, O_CREAT | O_TRUNC | O_WRONLY, 0644);
	bool created = fd >= 0 && ftruncate(fd, kImageSize) == 0;
	if (fd >= 0)
		close(fd);
	int mkfs = created ? run("mkfs -t bfs -q '%s' BfsIndexKeys > /dev/null "
		"2>&1", kImage) : -1;
	bool mounted = mkfs == 0
		&& run("mount -t bfs '%s' '%s' > /dev/null 2>&1", kImage,
			kMountPoint) == 0;
	if (!mounted) {
		report("key_size", false, "volume not set up: image %d, mkfs %d",
			created, mkfs);
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}

	BString scratch(kMountPoint);
	scratch << "/scratch";
		// the imported test creates it
	BString command("/boot/system/non-packaged/bin/bfs_index_key_size_check '");
	command << scratch << "' 2>&1";
	BString output;
	bigtime_t start = system_time();
	int exitCode = capture(command.String(), output);
	// the whole output in the serial log, the end of it in the detail
	printf("bfs_index_key_size_check: %s\n", output.String());
	report("key_size", exitCode == 0 && output.FindFirst("PASS") >= 0
			&& output.FindFirst("FAIL") < 0,
		"exit %d (want 0) after %.1f s: %s", exitCode,
		(system_time() - start) / 1e6, shown(output).String());

	BString checkCommand("checkfs --check-only '");
	checkCommand << kMountPoint << "' 2>&1";
	BString checkOutput;
	int checkCode = capture(checkCommand.String(), checkOutput);
	report("checkfs", checkCode == 0
			&& checkOutput.IFindFirst("error") < 0
			&& checkOutput.IFindFirst("invalid") < 0,
		"checkfs --check-only exit %d (want 0, no errors): %s", checkCode,
		shown(checkOutput).String());

	// the image's blocks must be free again for the tests after this one
	// (disk_engine_test needs 64 MiB on /boot)
	bool unmounted = unmount_image();
	// mounting the image registered a file disk for it, which keeps the
	// file, and its blocks, after the unmount and unlink
	int unregistered = run("diskimage unregister '%s' > /dev/null 2>&1",
		kImage);
	if (unmounted)
		unlink(kImage);
	long long freeAfter = boot_free_mib();
	for (int i = 0; i < 50 && freeAfter >= 0 && freeAfter < freeBefore - 1;
			i++) {
		snooze(100000);
		freeAfter = boot_free_mib();
	}
	report("cleanup", unmounted && freeAfter >= freeBefore - 1,
		"unmounted %s, file disk unregistered: exit %d, image removed; /boot "
		"%lld MiB free before, %lld MiB after", unmounted ? "yes" : "no",
		unregistered, freeBefore, freeAfter);

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

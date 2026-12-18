/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	BFS's journal (RenkuOS import, relay M-22 a, Renku #981: b21e125dc3,
	03c0d4e944), on a 16 MB BFS volume in an image file with 1 KiB blocks,
	whose log is 512 blocks (Volume::CalculateLogSize()).

	Many small transactions, each followed by sync(), make the log wrap
	often. The superblock's log_start and log_end are read from the image
	after every sync:

	  bfs_journal.log_wrap      over 1500 file and directory creations,
	                            each synced, log_start and log_end always
	                            stay below the log size and the log
	                            wrapped at least once. Before the fix an
	                            entry could fill the log exactly or end at
	                            its end: both became 512 (log end == log
	                            start: "empty") after about 1100 syncs,
	                            and later entries overwrote pending ones
	  bfs_journal.remount       the volume mounts again read-write and
	                            holds every entry made
	  bfs_journal.zero_log      a superblock with a zero-length log (only a
	                            damaged or crafted disk has one) mounts
	                            read-only and unmounts cleanly. Before, it
	                            mounted read-write and the kernel panicked
	                            in the block cache at unmount; it runs last
	                            for that reason
*/


#include <errno.h>
#include <fcntl.h>
#include <fs_info.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <OS.h>


#define SUITE "bfs_journal"

static const char* kImage = "/boot/home/bfs-journal-test.img";
static const char* kMountPoint = "/boot/home/bfs-journal-test-mnt";
static const off_t kImageSize = 16 * 1024 * 1024;
static const int kEntries = 1500;

// disk_super_block (bfs.h), 512 bytes into the volume, little endian
static const off_t kSuperBlock = 512;
static const off_t kLogLengthOffset = kSuperBlock + 94;
static const off_t kLogStartOffset = kSuperBlock + 96;
static const off_t kLogEndOffset = kSuperBlock + 104;

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[400];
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


struct LogState {
	uint16	length;
	int64	start;
	int64	end;
};


static bool
read_log(LogState& state)
{
	int fd = open(kImage, O_RDONLY);
	if (fd < 0)
		return false;
	bool ok = pread(fd, &state.length, sizeof(state.length),
			kLogLengthOffset) == sizeof(state.length)
		&& pread(fd, &state.start, sizeof(state.start), kLogStartOffset)
			== sizeof(state.start)
		&& pread(fd, &state.end, sizeof(state.end), kLogEndOffset)
			== sizeof(state.end);
	close(fd);
	return ok;
}


static bool
mount_image(bool* _readOnly = NULL)
{
	if (run("mount -t bfs '%s' '%s' > /dev/null 2>&1", kImage, kMountPoint)
			!= 0) {
		return false;
	}
	if (_readOnly != NULL) {
		fs_info info;
		dev_t device = dev_for_path(kMountPoint);
		*_readOnly = device >= 0 && fs_stat_dev(device, &info) == 0
			&& (info.flags & B_FS_IS_READONLY) != 0;
	}
	return true;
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


static int
count_entries()
{
	int count = 0;
	for (int i = 0; i < kEntries; i++) {
		char path[256];
		snprintf(path, sizeof(path), "%s/e%04d", kMountPoint, i);
		struct stat st;
		if (stat(path, &st) == 0)
			count++;
	}
	return count;
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);

	run("unmount '%s' > /dev/null 2>&1", kMountPoint);
	unlink(kImage);
	mkdir(kMountPoint, 0755);
	int fd = open(kImage, O_CREAT | O_TRUNC | O_WRONLY, 0644);
	bool created = fd >= 0 && ftruncate(fd, kImageSize) == 0;
	if (fd >= 0)
		close(fd);
	int mkfs = created ? run("mkfs -t bfs -q -o 'block_size 1024' '%s' "
		"BfsJournal > /dev/null 2>&1", kImage) : -1;
	bool mounted = mkfs == 0 && mount_image();
	LogState state = {};
	bool read = mounted && read_log(state);
	if (!read || state.length != 512) {
		report("log_wrap", false, "volume not set up: image %d, mkfs %d, "
			"mounted %d, superblock read %d, log of %u blocks (want 512)",
			created, mkfs, mounted, read, state.length);
		report("remount", false, "no volume");
		report("zero_log", false, "no volume");
		if (mounted)
			unmount_image();
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}

	// one small transaction per entry, each made durable at once
	int bad = 0;
	int wraps = 0;
	int firstBad = -1;
	int64 previousEnd = state.end;
	LogState badState = {};
	int made = 0;
	bigtime_t start = system_time();
	for (int i = 0; i < kEntries; i++) {
		char path[256];
		snprintf(path, sizeof(path), "%s/e%04d", kMountPoint, i);
		bool ok;
		if (i % 2 == 0) {
			int entry = open(path, O_CREAT | O_WRONLY, 0644);
			ok = entry >= 0;
			if (ok)
				close(entry);
		} else
			ok = mkdir(path, 0755) == 0;
		if (ok)
			made++;
		sync();
		if (!read_log(state))
			continue;
		if (state.start >= state.length || state.end >= state.length) {
			if (firstBad < 0) {
				firstBad = i + 1;
				badState = state;
			}
			bad++;
		}
		if (state.end < previousEnd)
			wraps++;
		previousEnd = state.end;
	}
	bigtime_t took = system_time() - start;
	if (firstBad >= 0) {
		report("log_wrap", false, "%d of %d syncs left the log pointers at "
			"or past the log's end, first after sync %d (start %" B_PRId64
			", end %" B_PRId64 ", log %u blocks); %d wraps, %.1f s", bad,
			kEntries, firstBad, badState.start, badState.end,
			badState.length, wraps, took / 1000000.0);
	} else {
		report("log_wrap", wraps > 0 && made == kEntries,
			"%d entries made, each synced: log_start and log_end always "
			"below %u; the log wrapped %d times (want at least 1), %.1f s",
			made, state.length, wraps, took / 1000000.0);
	}

	bool unmounted = unmount_image();
	bool readOnly = true;
	bool remounted = mount_image(&readOnly);
	int found = remounted ? count_entries() : 0;
	report("remount", unmounted && remounted && !readOnly && found == made,
		"unmounted %d; mounted again %d, read-only %d (want 0); %d of %d "
		"entries there", unmounted, remounted, readOnly, found, made);
	if (remounted)
		unmount_image();

	// a zero-length log, as only a damaged or crafted disk has
	uint16 zero = 0;
	fd = open(kImage, O_WRONLY);
	bool patched = fd >= 0 && pwrite(fd, &zero, sizeof(zero),
		kLogLengthOffset) == sizeof(zero);
	if (fd >= 0)
		close(fd);
	readOnly = false;
	bool zeroMounted = patched && mount_image(&readOnly);
	bool zeroUnmounted = zeroMounted && unmount_image();
	report("zero_log", patched && zeroMounted && readOnly && zeroUnmounted,
		"log length set to 0: %d; mounted %d, read-only %d (want 1), "
		"unmounted %d", patched, zeroMounted, readOnly, zeroUnmounted);

	// mounting the image registered a file disk for it, which keeps the
	// file, and its 16 MB, after the unmount and unlink: the tests after
	// this one need the space (disk_engine_test makes a 64 MiB image)
	run("diskimage unregister '%s' > /dev/null 2>&1", kImage);
	unlink(kImage);
	rmdir(kMountPoint);
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}

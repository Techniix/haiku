/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * Renguin's /sys and uevents (batch 17, roadmap R8; static glibc program).
 * One line per part that worked, then "ok".
 *
 *  tree     the directories programs look for: class/input, class/net,
 *           class/sound, class/video4linux, bus/usb/devices, dev/char,
 *           dev/block, devices/system/cpu; "/sys" lists them
 *  cpu      devices/system/cpu/online and possible match the processor
 *           count, cpu<N> directories for each, glibc's get_nprocs_conf()
 *  net      class/net/lo is a link into devices/virtual/net, its ifindex
 *           is if_nametoindex("lo"), its uevent names it
 *  input    a uinput pad appears as class/input/input<N> (UI_GET_SYSNAME)
 *           with name, id/vendor, id/product, capabilities/key (BTN_SOUTH),
 *           and class/input/event<N> with a "dev" that matches stat() of
 *           /dev/input/event<N>, device and subsystem links, a uevent with
 *           DEVNAME
 *  links    dev/char/<major>:<minor> resolves (realpath) to the event
 *           node's directory under devices/virtual/input
 *  uevent   NETLINK_KOBJECT_UEVENT: "add@" for input<N> and event<N> in the
 *           kernel's format, from port 0 to group 1
 *  udevfmt  group 2 gets udevd's "libudev" format with ID_INPUT_JOYSTICK
 *  kcred    (fix/udev-chromium-root) with SO_PASSCRED, a uevent's
 *           credentials are the kernel's: uid 0, gid 0, pid 0, also for a
 *           normal-user program (which sees Renga's user, host uid 0, as
 *           1000). eudev's and systemd's libudev drop a uevent whose
 *           sender uid is not 0 (Chromium's and SDL's hot-plug)
 *  remove   UI_DEV_DESTROY: "remove@" for event<N>, then input<N>, and the
 *           directory is gone
 *  readonly writing an attribute or making a directory fails
 *  chase    open("/", O_PATH) then openat(..., "sys", O_PATH|O_NOFOLLOW):
 *           /sys from a descriptor of the root, and O_PATH|O_NOFOLLOW of a
 *           /sys link gives the link (systemd's chase()), which read()
 *           refuses with EBADF
 *  inject   (PR #99 review) a pad whose name holds a quote, newlines and
 *           variables: no variable of the name's arrives on netlink (kernel
 *           or udevd format) or appears in the uevent file
 *  nlcap    (PR #99 review) one team cannot take every netlink socket: it
 *           is refused before the table is full, and another team can then
 *           still open NETLINK_ROUTE
 *  nlreuse  (fix/unix-dgram-free) a closed netlink socket gives its slot
 *           back: 600 sockets opened and closed one after another, well
 *           past the table and the team's share
 */

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <linux/netlink.h>
#include <linux/uinput.h>
#include <net/if.h>
#include <poll.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>


#define CHECK(condition, ...) \
	do { \
		if (!(condition)) { \
			printf("FAIL %s:%d: ", __func__, __LINE__); \
			printf(__VA_ARGS__); \
			printf(" (errno %d %s)\n", errno, strerror(errno)); \
			exit(1); \
		} \
	} while (0)


static int
read_text(const char* path, char* buffer, size_t size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ssize_t length = read(fd, buffer, size - 1);
	close(fd);
	if (length < 0)
		return -1;
	buffer[length] = '\0';
	return (int)length;
}


static int
is_dir(const char* path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}


static int
lists(const char* directory, const char* name)
{
	DIR* dir = opendir(directory);
	if (dir == NULL)
		return 0;
	int found = 0;
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (strcmp(entry->d_name, name) == 0)
			found = 1;
	}
	closedir(dir);
	return found;
}


//! The count in "0", "0-3" (one range, as Renguin writes it).
static int
range_count(const char* text)
{
	int first = 0, last = 0;
	if (sscanf(text, "%d-%d", &first, &last) == 2)
		return last - first + 1;
	return sscanf(text, "%d", &first) == 1 ? 1 : -1;
}


static void
test_tree(void)
{
	static const char* const kDirectories[] = {
		"/sys", "/sys/class/input", "/sys/class/net", "/sys/class/sound",
		"/sys/class/video4linux", "/sys/bus/usb/devices", "/sys/dev/char",
		"/sys/dev/block", "/sys/devices/system/cpu", "/sys/devices/virtual",
		NULL
	};
	for (int i = 0; kDirectories[i] != NULL; i++)
		CHECK(is_dir(kDirectories[i]), "%s", kDirectories[i]);
	CHECK(lists("/sys", "class") && lists("/sys", "devices")
		&& lists("/sys", "bus") && lists("/sys", "dev"), "listing /sys");
	struct stat st;
	CHECK(stat("/sys/nothing", &st) != 0 && errno == ENOENT, "/sys/nothing");
	printf("tree\n");
}


static void
test_cpu(void)
{
	char text[64];
	int cpus = (int)sysconf(_SC_NPROCESSORS_ONLN);
	CHECK(read_text("/sys/devices/system/cpu/online", text, sizeof(text)) > 0
		&& range_count(text) == cpus, "online \"%s\", %d CPUs", text, cpus);
	CHECK(read_text("/sys/devices/system/cpu/possible", text, sizeof(text))
		> 0 && range_count(text) == cpus, "possible \"%s\"", text);
	for (int i = 0; i < cpus; i++) {
		char path[64];
		snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d", i);
		CHECK(is_dir(path), "%s", path);
	}
	CHECK(get_nprocs_conf() == cpus, "get_nprocs_conf() %d", get_nprocs_conf());
	printf("cpu\n");
}


static void
test_net(void)
{
	char target[PATH_MAX], text[256];
	ssize_t length = readlink("/sys/class/net/lo", target, sizeof(target) - 1);
	CHECK(length > 0, "readlink class/net/lo");
	target[length] = '\0';
	CHECK(strcmp(target, "../../devices/virtual/net/lo") == 0, "lo -> %s",
		target);
	CHECK(read_text("/sys/class/net/lo/ifindex", text, sizeof(text)) > 0
		&& (unsigned)atoi(text) == if_nametoindex("lo"), "ifindex \"%s\"",
		text);
	CHECK(read_text("/sys/class/net/lo/uevent", text, sizeof(text)) > 0
		&& strstr(text, "INTERFACE=lo\n") != NULL, "uevent \"%s\"", text);
	printf("net\n");
}


static int
uevent_socket(unsigned groups)
{
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC,
		NETLINK_KOBJECT_UEVENT);
	CHECK(fd >= 0, "socket NETLINK_KOBJECT_UEVENT");
	struct sockaddr_nl address;
	memset(&address, 0, sizeof(address));
	address.nl_family = AF_NETLINK;
	address.nl_groups = groups;
	CHECK(bind(fd, (struct sockaddr*)&address, sizeof(address)) == 0,
		"bind groups %#x", groups);
	return fd;
}


// the credentials of the last uevent wait_uevent() returned, when the
// socket has SO_PASSCRED (kcred)
static struct ucred sLastCredentials;
static int sLastCredentialsValid;


/*!	Waits for the uevent "<action>@<devpath>" (kernel format) or, with
	\a udevFormat, for udevd's format naming that DEVPATH, and returns its
	properties in \a properties (NUL-separated, \a _length bytes).
*/
static int
wait_uevent(int fd, const char* action, const char* devpath, int udevFormat,
	char* properties, size_t size, size_t* _length, unsigned* _groups)
{
	for (int round = 0; round < 50; round++) {
		struct pollfd poller = { fd, POLLIN, 0 };
		if (poll(&poller, 1, 200) != 1)
			continue;
		char buffer[8192];
		struct sockaddr_nl source;
		struct iovec iov = { buffer, sizeof(buffer) - 1 };
		struct msghdr message;
		union {
			char buffer[CMSG_SPACE(sizeof(struct ucred))];
			struct cmsghdr align;
		} control;
		memset(&message, 0, sizeof(message));
		message.msg_name = &source;
		message.msg_namelen = sizeof(source);
		message.msg_iov = &iov;
		message.msg_iovlen = 1;
		message.msg_control = control.buffer;
		message.msg_controllen = sizeof(control.buffer);
		memset(&source, 0, sizeof(source));
		ssize_t length = recvmsg(fd, &message, 0);
		if (length <= 0)
			continue;
		sLastCredentialsValid = 0;
		struct cmsghdr* header = CMSG_FIRSTHDR(&message);
		if (header != NULL && header->cmsg_level == SOL_SOCKET
			&& header->cmsg_type == SCM_CREDENTIALS) {
			memcpy(&sLastCredentials, CMSG_DATA(header),
				sizeof(sLastCredentials));
			sLastCredentialsValid = 1;
		}
		buffer[length] = '\0';
		char wanted[256];
		size_t start;
		if (udevFormat) {
			if (length < 40 || strcmp(buffer, "libudev") != 0)
				continue;
			unsigned offset;
			memcpy(&offset, buffer + 16, sizeof(offset));
			start = offset;
		} else {
			snprintf(wanted, sizeof(wanted), "%s@%s", action, devpath);
			if (strcmp(buffer, wanted) != 0)
				continue;
			start = strlen(buffer) + 1;
		}
		// the ACTION and DEVPATH properties must match too
		snprintf(wanted, sizeof(wanted), "DEVPATH=%s", devpath);
		int devpathFound = 0, actionFound = 0;
		char actionText[64];
		snprintf(actionText, sizeof(actionText), "ACTION=%s", action);
		for (size_t i = start; i < (size_t)length;
				i += strlen(buffer + i) + 1) {
			if (strcmp(buffer + i, wanted) == 0)
				devpathFound = 1;
			if (strcmp(buffer + i, actionText) == 0)
				actionFound = 1;
		}
		if (!devpathFound || !actionFound)
			continue;
		size_t copy = (size_t)length - start;
		if (copy > size)
			copy = size;
		memcpy(properties, buffer + start, copy);
		*_length = copy;
		if (_groups != NULL)
			*_groups = source.nl_groups | (source.nl_pid << 8);
		return 1;
	}
	return 0;
}


static int
has_property(const char* properties, size_t length, const char* property)
{
	for (size_t i = 0; i < length; i += strlen(properties + i) + 1) {
		if (strcmp(properties + i, property) == 0)
			return 1;
	}
	return 0;
}


static void
test_device(void)
{
	int kernel = uevent_socket(1);
	int udev = uevent_socket(2);
	int on = 1;
	CHECK(setsockopt(udev, SOL_SOCKET, SO_PASSCRED, &on, sizeof(on)) == 0,
		"SO_PASSCRED");

	int pad = open("/dev/uinput", O_RDWR | O_CLOEXEC);
	CHECK(pad >= 0, "open /dev/uinput");
	CHECK(ioctl(pad, UI_SET_EVBIT, EV_KEY) == 0, "UI_SET_EVBIT EV_KEY");
	CHECK(ioctl(pad, UI_SET_EVBIT, EV_ABS) == 0, "UI_SET_EVBIT EV_ABS");
	int buttons[] = { BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_START };
	for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++)
		CHECK(ioctl(pad, UI_SET_KEYBIT, buttons[i]) == 0, "UI_SET_KEYBIT");
	int axes[] = { ABS_X, ABS_Y, ABS_RX, ABS_RY };
	for (size_t i = 0; i < sizeof(axes) / sizeof(axes[0]); i++) {
		CHECK(ioctl(pad, UI_SET_ABSBIT, axes[i]) == 0, "UI_SET_ABSBIT");
		struct uinput_abs_setup setup;
		memset(&setup, 0, sizeof(setup));
		setup.code = axes[i];
		setup.absinfo.minimum = -32768;
		setup.absinfo.maximum = 32767;
		CHECK(ioctl(pad, UI_ABS_SETUP, &setup) == 0, "UI_ABS_SETUP");
	}
	struct uinput_setup setup;
	memset(&setup, 0, sizeof(setup));
	setup.id.bustype = BUS_USB;
	setup.id.vendor = 0x2dc8;
	setup.id.product = 0x310a;
	setup.id.version = 0x0114;
	strcpy(setup.name, "Renguin sysfs pad");
	CHECK(ioctl(pad, UI_DEV_SETUP, &setup) == 0, "UI_DEV_SETUP");
	CHECK(ioctl(pad, UI_DEV_CREATE) == 0, "UI_DEV_CREATE");
	char sysname[32] = "";
	CHECK(ioctl(pad, UI_GET_SYSNAME(sizeof(sysname)), sysname) >= 0
		&& strncmp(sysname, "input", 5) == 0, "UI_GET_SYSNAME \"%s\"",
		sysname);
	int index = atoi(sysname + 5);

	char path[256], text[4096], target[PATH_MAX];
	snprintf(path, sizeof(path), "/sys/class/input/%s/name", sysname);
	CHECK(read_text(path, text, sizeof(text)) > 0
		&& strcmp(text, "Renguin sysfs pad\n") == 0, "%s \"%s\"", path, text);
	snprintf(path, sizeof(path), "/sys/class/input/%s/id/vendor", sysname);
	CHECK(read_text(path, text, sizeof(text)) > 0
		&& strcmp(text, "2dc8\n") == 0, "%s \"%s\"", path, text);
	snprintf(path, sizeof(path), "/sys/class/input/%s/id/product", sysname);
	CHECK(read_text(path, text, sizeof(text)) > 0
		&& strcmp(text, "310a\n") == 0, "%s \"%s\"", path, text);
	// capabilities/key: words of 64 bits, highest first; BTN_SOUTH is
	// 0x130, bit 48 of word 4
	snprintf(path, sizeof(path), "/sys/class/input/%s/capabilities/key",
		sysname);
	CHECK(read_text(path, text, sizeof(text)) > 0, "%s", path);
	{
		unsigned long words[16];
		int count = 0;
		char* save = NULL;
		for (char* word = strtok_r(text, " \n", &save); word != NULL
				&& count < 16; word = strtok_r(NULL, " \n", &save)) {
			words[count++] = strtoul(word, NULL, 16);
		}
		int south = BTN_SOUTH / 64;
		CHECK(count > south
			&& (words[count - 1 - south] >> (BTN_SOUTH % 64) & 1) != 0,
			"capabilities/key without BTN_SOUTH (%d words)", count);
	}
	snprintf(path, sizeof(path), "/sys/class/input/%s/capabilities/ev",
		sysname);
	CHECK(read_text(path, text, sizeof(text)) > 0
		&& (strtoul(text, NULL, 16) & ((1 << EV_KEY) | (1 << EV_ABS)))
			== ((1 << EV_KEY) | (1 << EV_ABS)), "%s \"%s\"", path, text);

	char eventDevice[64];
	snprintf(eventDevice, sizeof(eventDevice), "/dev/input/event%d", index);
	struct stat st;
	for (int i = 0; i < 100 && stat(eventDevice, &st) != 0; i++)
		usleep(20000);
	CHECK(stat(eventDevice, &st) == 0, "stat %s", eventDevice);
	char devText[32];
	snprintf(devText, sizeof(devText), "%u:%u\n", major(st.st_rdev),
		minor(st.st_rdev));
	snprintf(path, sizeof(path), "/sys/class/input/event%d/dev", index);
	CHECK(read_text(path, text, sizeof(text)) > 0
		&& strcmp(text, devText) == 0, "%s \"%s\", stat %s", path, text,
		devText);
	snprintf(path, sizeof(path), "/sys/class/input/event%d/uevent", index);
	char wanted[64];
	snprintf(wanted, sizeof(wanted), "DEVNAME=input/event%d\n", index);
	CHECK(read_text(path, text, sizeof(text)) > 0
		&& strstr(text, wanted) != NULL, "%s \"%s\"", path, text);
	snprintf(path, sizeof(path), "/sys/class/input/event%d/device/name", index);
	CHECK(read_text(path, text, sizeof(text)) > 0
		&& strcmp(text, "Renguin sysfs pad\n") == 0, "%s \"%s\"", path, text);
	snprintf(path, sizeof(path), "/sys/class/input/event%d/subsystem", index);
	ssize_t length = readlink(path, target, sizeof(target) - 1);
	CHECK(length > 0, "readlink %s", path);
	target[length] = '\0';
	CHECK(strcmp(target, "../../../../../class/input") == 0, "%s -> %s",
		path, target);
	snprintf(path, sizeof(path), "/sys/class/input/%s/uevent", sysname);
	CHECK(read_text(path, text, sizeof(text)) > 0
		&& strstr(text, "NAME=\"Renguin sysfs pad\"\n") != NULL
		&& strstr(text, "\nEV=") != NULL && strstr(text, "\nKEY=") != NULL
		&& strstr(text, "\nMODALIAS=input:b0003v2DC8p310Ae0114-") != NULL,
		"%s \"%s\"", path, text);
	printf("input\n");

	snprintf(path, sizeof(path), "/sys/dev/char/%u:%u", major(st.st_rdev),
		minor(st.st_rdev));
	CHECK(realpath(path, target) != NULL, "realpath %s", path);
	snprintf(wanted, sizeof(wanted),
		"/sys/devices/virtual/input/input%d/event%d", index, index);
	CHECK(strcmp(target, wanted) == 0, "%s -> %s", path, target);
	printf("links\n");

	char properties[4096];
	size_t propertiesLength;
	unsigned groups = 0;
	char inputPath[64], eventPath[80];
	snprintf(inputPath, sizeof(inputPath), "/devices/virtual/input/input%d",
		index);
	snprintf(eventPath, sizeof(eventPath), "%s/event%d", inputPath, index);
	CHECK(wait_uevent(kernel, "add", inputPath, 0, properties,
		sizeof(properties), &propertiesLength, &groups), "add %s", inputPath);
	CHECK(groups == 1, "source group %#x, port %u", groups & 0xff,
		groups >> 8);
	CHECK(has_property(properties, propertiesLength, "SUBSYSTEM=input")
		&& has_property(properties, propertiesLength,
			"NAME=\"Renguin sysfs pad\""), "add %s properties", inputPath);
	CHECK(wait_uevent(kernel, "add", eventPath, 0, properties,
		sizeof(properties), &propertiesLength, NULL), "add %s", eventPath);
	snprintf(wanted, sizeof(wanted), "DEVNAME=input/event%d", index);
	CHECK(has_property(properties, propertiesLength, wanted),
		"add %s without %s", eventPath, wanted);
	printf("uevent\n");

	CHECK(wait_uevent(udev, "add", eventPath, 1, properties,
		sizeof(properties), &propertiesLength, NULL), "udev add %s",
		eventPath);
	CHECK(has_property(properties, propertiesLength, "ID_INPUT_JOYSTICK=1")
		&& has_property(properties, propertiesLength, wanted),
		"udev add without ID_INPUT_JOYSTICK");
	printf("udevfmt\n");
	CHECK(sLastCredentialsValid, "no SCM_CREDENTIALS with the uevent");
	CHECK(sLastCredentials.uid == 0 && sLastCredentials.gid == 0
		&& sLastCredentials.pid == 0, "uevent credentials uid %u gid %u "
		"pid %d (want the kernel's, 0 0 0; this program's uid %u)",
		(unsigned)sLastCredentials.uid, (unsigned)sLastCredentials.gid,
		(int)sLastCredentials.pid, (unsigned)getuid());
	printf("kcred\n");

	CHECK(ioctl(pad, UI_DEV_DESTROY) == 0, "UI_DEV_DESTROY");
	CHECK(wait_uevent(kernel, "remove", eventPath, 0, properties,
		sizeof(properties), &propertiesLength, NULL), "remove %s", eventPath);
	CHECK(wait_uevent(kernel, "remove", inputPath, 0, properties,
		sizeof(properties), &propertiesLength, NULL), "remove %s", inputPath);
	snprintf(path, sizeof(path), "/sys/class/input/%s", sysname);
	CHECK(lstat(path, &st) != 0 && errno == ENOENT, "%s still there", path);
	printf("remove\n");
	close(pad);
	close(kernel);
	close(udev);
}


static void
test_readonly(void)
{
	int fd = open("/sys/devices/system/cpu/online", O_WRONLY);
	CHECK(fd < 0 && (errno == EACCES || errno == EPERM || errno == EROFS),
		"open for writing: %d", fd);
	CHECK(mkdir("/sys/class/renga", 0755) != 0
		&& (errno == EACCES || errno == EROFS || errno == EPERM), "mkdir in /sys");
	printf("readonly\n");
}


static void
test_chase(void)
{
	int root = open("/", O_PATH | O_DIRECTORY | O_CLOEXEC);
	CHECK(root >= 0, "open / O_PATH");
	int sys = openat(root, "sys", O_PATH | O_NOFOLLOW | O_CLOEXEC);
	CHECK(sys >= 0, "openat(/, sys)");
	int class = openat(sys, "class", O_PATH | O_NOFOLLOW | O_CLOEXEC);
	CHECK(class >= 0, "openat(sys, class)");
	int net = openat(class, "net", O_PATH | O_NOFOLLOW | O_CLOEXEC);
	CHECK(net >= 0, "openat(class, net)");
	int lo = openat(net, "lo", O_PATH | O_NOFOLLOW | O_CLOEXEC);
	CHECK(lo >= 0, "openat(net, lo) O_PATH|O_NOFOLLOW");
	struct stat st;
	CHECK(fstat(lo, &st) == 0 && S_ISLNK(st.st_mode), "fstat lo: %o",
		st.st_mode);
	char byte;
	errno = 0;
	CHECK(read(lo, &byte, 1) == -1 && errno == EBADF, "read of the O_PATH "
		"link descriptor");
	char target[256];
	ssize_t length = readlinkat(net, "lo", target, sizeof(target) - 1);
	CHECK(length > 0, "readlinkat(net, lo)");
	target[length] = '\0';
	CHECK(strcmp(target, "../../devices/virtual/net/lo") == 0, "lo -> %s",
		target);
	int parent = openat(net, "..", O_PATH | O_DIRECTORY | O_CLOEXEC);
	CHECK(parent >= 0 && fstat(parent, &st) == 0 && S_ISDIR(st.st_mode),
		"openat(net, ..)");
	CHECK(faccessat(sys, "devices/virtual/net/lo/uevent", F_OK, 0) == 0,
		"faccessat uevent");
	close(parent);
	close(lo);
	close(net);
	close(class);
	close(sys);
	close(root);
	printf("chase\n");
}


//! Every property of a NUL-separated list must be one of the device's own.
static int
foreign_property(const char* properties, size_t length)
{
	for (size_t i = 0; i < length; i += strlen(properties + i) + 1) {
		const char* p = properties + i;
		if (strncmp(p, "INJECTED", 8) == 0 || strncmp(p, "DEVNAME=bogus", 13) == 0
			|| strncmp(p, "ID_INPUT_KEYBOARD", 17) == 0)
			return 1;
	}
	return 0;
}


static void
test_inject(void)
{
	int kernel = uevent_socket(1);
	int udev = uevent_socket(2);
	int pad = open("/dev/uinput", O_RDWR | O_CLOEXEC);
	CHECK(pad >= 0, "open /dev/uinput");
	CHECK(ioctl(pad, UI_SET_EVBIT, EV_KEY) == 0, "UI_SET_EVBIT");
	CHECK(ioctl(pad, UI_SET_KEYBIT, BTN_SOUTH) == 0, "UI_SET_KEYBIT");
	struct uinput_setup setup;
	memset(&setup, 0, sizeof(setup));
	setup.id.bustype = BUS_USB;
	setup.id.vendor = 0x1209;
	setup.id.product = 0x0002;
	strcpy(setup.name, "x\"\nDEVNAME=bogus\nID_INPUT_KEYBOARD=1\rINJECTED=1\t");
	CHECK(ioctl(pad, UI_DEV_SETUP, &setup) == 0, "UI_DEV_SETUP");
	CHECK(ioctl(pad, UI_DEV_CREATE) == 0, "UI_DEV_CREATE");
	char sysname[32] = "";
	CHECK(ioctl(pad, UI_GET_SYSNAME(sizeof(sysname)), sysname) >= 0,
		"UI_GET_SYSNAME");
	int index = atoi(sysname + 5);
	char inputPath[64], eventPath[80];
	snprintf(inputPath, sizeof(inputPath), "/devices/virtual/input/input%d",
		index);
	snprintf(eventPath, sizeof(eventPath), "%s/event%d", inputPath, index);

	char properties[4096];
	size_t length;
	CHECK(wait_uevent(kernel, "add", inputPath, 0, properties,
		sizeof(properties), &length, NULL), "add %s", inputPath);
	CHECK(!foreign_property(properties, length), "the name's variables "
		"arrived (kernel format)");
	CHECK(wait_uevent(udev, "add", inputPath, 1, properties,
		sizeof(properties), &length, NULL), "udev add %s", inputPath);
	CHECK(!foreign_property(properties, length), "the name's variables "
		"arrived (udevd format)");

	char path[128], text[4096];
	snprintf(path, sizeof(path), "/sys/class/input/%s/uevent", sysname);
	CHECK(read_text(path, text, sizeof(text)) > 0, "%s", path);
	int lines = 0;
	for (char* line = text; *line != '\0'; lines++) {
		CHECK(strncmp(line, "DEVNAME=", 8) != 0
			&& strncmp(line, "ID_INPUT", 8) != 0
			&& strncmp(line, "INJECTED", 8) != 0, "uevent file line \"%.40s\"",
			line);
		char* end = strchr(line, '\n');
		if (end == NULL)
			break;
		line = end + 1;
	}
	CHECK(ioctl(pad, UI_DEV_DESTROY) == 0, "UI_DEV_DESTROY");
	close(pad);
	close(kernel);
	close(udev);
	printf("inject\n");
}


static void
test_netlink_cap(void)
{
	int fds[300];
	int count = 0;
	while (count < 300) {
		int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
		if (fd < 0)
			break;
		fds[count++] = fd;
	}
	CHECK(count < 300, "%d netlink sockets in one team", count);
	pid_t child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		// the parent's sockets are inherited and still open: the table
		// must still have room for another team's
		int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
		_exit(fd >= 0 ? 0 : 1);
	}
	int status = 0;
	CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status)
		&& WEXITSTATUS(status) == 0, "another team could not open "
		"NETLINK_ROUTE after %d sockets of one team", count);
	for (int i = 0; i < count; i++)
		close(fds[i]);
	printf("nlcap\n");
}


static void
test_netlink_reuse(void)
{
	for (int i = 0; i < 600; i++) {
		int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
		CHECK(fd >= 0, "netlink socket %d of 600 after closing the others",
			i + 1);
		CHECK(close(fd) == 0, "close");
	}
	printf("nlreuse\n");
}


/*!	A uevent socket made inside a network namespace of its own gets no
	uevents (they describe the host's devices; Linux sends them to the
	initial namespace's sockets only), while one outside gets the pad's.
*/
static void
test_netns_uevent(void)
{
	int ready[2], result[2];
	CHECK(pipe(ready) == 0 && pipe(result) == 0, "pipe");
	pid_t child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		close(ready[0]);
		close(result[0]);
		int count = -1;
		if (unshare(CLONE_NEWUSER | CLONE_NEWNET) == 0) {
			int fd = uevent_socket(1 | 2);
			char byte = 'r';
			if (write(ready[1], &byte, 1) != 1)
				_exit(1);
			// everything that arrives within 2 s of the pad's creation
			count = 0;
			for (int round = 0; round < 10; round++) {
				struct pollfd poller = { fd, POLLIN, 0 };
				if (poll(&poller, 1, 200) != 1)
					continue;
				char buffer[8192];
				if (recv(fd, buffer, sizeof(buffer), 0) > 0)
					count++;
			}
		} else {
			char byte = 'e';
			if (write(ready[1], &byte, 1) != 1)
				_exit(1);
		}
		_exit(write(result[1], &count, sizeof(count)) == sizeof(count)
			? 0 : 1);
	}
	close(ready[1]);
	close(result[1]);
	char byte = 0;
	CHECK(read(ready[0], &byte, 1) == 1 && byte == 'r',
		"unshare(CLONE_NEWUSER | CLONE_NEWNET) in the child (%c)", byte);

	int outside = uevent_socket(1);
	int pad = open("/dev/uinput", O_RDWR | O_CLOEXEC);
	CHECK(pad >= 0, "open /dev/uinput");
	CHECK(ioctl(pad, UI_SET_EVBIT, EV_KEY) == 0
		&& ioctl(pad, UI_SET_KEYBIT, BTN_SOUTH) == 0, "UI_SET_*BIT");
	struct uinput_setup setup;
	memset(&setup, 0, sizeof(setup));
	setup.id.bustype = BUS_USB;
	setup.id.vendor = 0x2dc8;
	setup.id.product = 0x310b;
	strcpy(setup.name, "Renguin netns pad");
	CHECK(ioctl(pad, UI_DEV_SETUP, &setup) == 0
		&& ioctl(pad, UI_DEV_CREATE) == 0, "UI_DEV_CREATE");
	char sysname[32] = "";
	CHECK(ioctl(pad, UI_GET_SYSNAME(sizeof(sysname)), sysname) >= 0
		&& strncmp(sysname, "input", 5) == 0, "UI_GET_SYSNAME");
	char inputPath[64];
	snprintf(inputPath, sizeof(inputPath), "/devices/virtual/input/%s",
		sysname);
	char properties[4096];
	size_t propertiesLength;
	CHECK(wait_uevent(outside, "add", inputPath, 0, properties,
		sizeof(properties), &propertiesLength, NULL),
		"add %s outside the namespace", inputPath);

	int count = -2;
	CHECK(read(result[0], &count, sizeof(count)) == sizeof(count),
		"the child's count");
	CHECK(count == 0, "%d uevents inside the network namespace", count);
	int status = 0;
	CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status)
		&& WEXITSTATUS(status) == 0, "child status %#x", status);
	ioctl(pad, UI_DEV_DESTROY);
	close(pad);
	close(outside);
	close(ready[0]);
	close(result[0]);
	printf("netns\n");
}

int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	test_tree();
	test_cpu();
	test_net();
	test_device();
	test_readonly();
	test_inject();
	test_netlink_cap();
	test_netns_uevent();
	test_netlink_reuse();
	test_chase();
	printf("ok\n");
	return 0;
}

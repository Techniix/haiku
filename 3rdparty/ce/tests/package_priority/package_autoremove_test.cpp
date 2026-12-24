/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test of the package kit's autoremove and hold (RenkuOS #241,
	#242 and #485, batch 21, relay M-22 e), through pkgman. No network: the
	test builds its own packages and a local repository with "package
	create" and "package_repo create", as package_boundary_test does, and
	moves the other repositories' configurations aside while it runs.

	Repository CETestAuto: cetestalib-1-1, cetestaapp-1-1 (requires
	cetestalib), cetestalib2-1-1, cetestaapp2-1-1 (requires cetestalib2),
	cetestakeep-1-1, cetestahold-1-1 (later -2-1 instead).

	  install.records_auto     "pkgman install cetestaapp" brings
	                           cetestalib, which is listed in
	                           administrative/auto_installed_packages;
	                           cetestaapp is not
	  uninstall.removes_unneeded  uninstalling cetestaapp removes
	                           cetestalib too, and the list forgets it
	  uninstall.keeps_explicit a dependency installed on request first
	                           (cetestalib2) stays when cetestaapp2 goes
	  switch_off.keeps         with "on_uninstall off" in
	                           /boot/system/settings/package-autoremove
	                           (Renga Depot's switch), the uninstall leaves
	                           cetestalib installed and listed
	  autoremove.removes       then "pkgman autoremove -y" removes it
	  mark_auto.autoremove     "pkgman mark-auto cetestakeep" and
	                           autoremove remove an explicit package
	  busy.install_waits       an install whose commit arrives while
	                           package_daemon handles the file events of an
	                           earlier change waits for it, instead of
	                           failing with "Another package operation is
	                           already in progress."
	  hold.lists               "pkgman hold cetestahold" lists it
	  hold.update_kept         with -2-1 in the repository, "pkgman
	                           update" keeps -1-1
	  hold.full_sync_kept      so does "pkgman full-sync"
	  unhold.updates           after "pkgman unhold", update brings -2-1

	Output format: see 3rdparty/ce/README.md.
*/


#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <StorageDefs.h>


#define SUITE "pkg_autoremove"


static const char* kWorkDir = "/tmp/ce-pkg-autoremove";
static const char* kSavedConfigs = "/tmp/ce-pkg-autoremove-saved-configs";
static const char* kConfigDir = "/boot/system/settings/package-repositories";
static const char* kCacheDir = "/boot/system/cache/package-repositories";
static const char* kSystemPackages = "/boot/system/packages";
static const char* kAutoFile
	= "/boot/system/packages/administrative/auto_installed_packages";
static const char* kHeldFile
	= "/boot/system/packages/administrative/held_packages";
static const char* kSwitchFile = "/boot/system/settings/package-autoremove";
static const char* kRepository = "CETestAuto";
static const char* kIdentifier = "tag:renga.invalid,2026:cetestauto";
static const char* kPackages[] = { "cetestaapp", "cetestaapp2", "cetestalib",
	"cetestalib2", "cetestakeep", "cetestahold" };

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[768];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);

	for (char* c = detail; *c != '\0'; c++) {
		if (*c == '\n' || *c == '\r' || *c == '\t')
			*c = ' ';
	}
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


static bool
write_file(const std::string& path, const std::string& content)
{
	FILE* file = fopen(path.c_str(), "w");
	if (file == NULL)
		return false;
	bool ok = fwrite(content.data(), 1, content.size(), file)
		== content.size();
	return fclose(file) == 0 && ok;
}


static std::string
read_file(const std::string& path)
{
	std::string text;
	FILE* file = fopen(path.c_str(), "r");
	if (file == NULL)
		return text;
	char buffer[4096];
	size_t length;
	while ((length = fread(buffer, 1, sizeof(buffer), file)) > 0
			&& text.size() < 256 * 1024) {
		text.append(buffer, length);
	}
	fclose(file);
	return text;
}


/*!	Runs \a command with sh, \a input on its standard input, returns its
	exit status (-1 after \a timeout seconds, when it is killed) and its
	combined stdout/stderr in \a output. Prints a CE-INFO line every 15 s,
	since the harness takes 90 s of serial silence for a hang.
*/
static int
run(const std::string& command, std::string& output,
	const char* input = NULL, int timeout = 600)
{
	output.clear();
	std::string inputPath = "/tmp/ce-pkg-autoremove.in";
	std::string outputPath = "/tmp/ce-pkg-autoremove.out";
	write_file(inputPath, input != NULL ? input : "");

	pid_t child = fork();
	if (child < 0)
		return -1;
	if (child == 0) {
		setpgid(0, 0);
		execl("/bin/sh", "sh", "-c", ("{ " + command + "\n} < " + inputPath
			+ " > " + outputPath + " 2>&1").c_str(), (char*)NULL);
		_exit(127);
	}

	time_t start = time(NULL);
	time_t last = start;
	int status = 0;
	bool killed = false;
	while (waitpid(child, &status, WNOHANG) != child) {
		time_t now = time(NULL);
		if (now - last >= 15) {
			last = now;
			printf("CE-INFO package_autoremove_test: running \"%s\", %d s\n",
				command.c_str(), (int)(now - start));
			fflush(stdout);
		}
		if (now - start > timeout) {
			kill(-child, SIGKILL);
			kill(child, SIGKILL);
			waitpid(child, &status, 0);
			killed = true;
			break;
		}
		usleep(100000);
	}
	output = read_file(outputPath);
	unlink(inputPath.c_str());
	unlink(outputPath.c_str());
	if (killed)
		return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}


static bool
active(const char* name, const char* version)
{
	return access((std::string(kSystemPackages) + "/" + name + "-" + version
		+ "-any.hpkg").c_str(), F_OK) == 0;
}


static bool
installed(const char* name)
{
	std::string output;
	return run(std::string("ls ") + kSystemPackages + "/" + name
		+ "-*-any.hpkg", output) == 0;
}


//! Whether the list file \a path has the line \a name.
static bool
listed(const char* path, const char* name)
{
	std::string text = "\n" + read_file(path) + "\n";
	return text.find(std::string("\n") + name + "\n") != std::string::npos;
}


static std::string
excerpt(const std::string& output, size_t length = 240)
{
	std::string text = output.size() > length
		? output.substr(output.size() - length) : output;
	for (size_t i = 0; i < text.size(); i++) {
		if (text[i] == '\n')
			text[i] = ' ';
	}
	return text;
}


static std::string
package_directory()
{
	return std::string(kWorkDir) + "/" + kRepository + "/packages";
}


static bool
make_package(const char* name, const char* version, const char* extra,
	std::string& error)
{
	std::string content = std::string(kWorkDir) + "/content-" + name + "-"
		+ version;
	// where the repository's base URL finds it
	std::string directory = package_directory();
	std::string output;
	if (run("mkdir -p " + content + " " + directory, output) != 0) {
		error = "mkdir: " + output;
		return false;
	}

	std::string providedVersion(version);
	providedVersion = providedVersion.substr(0, providedVersion.find('-'));
	char text[2048];
	snprintf(text, sizeof(text),
		"name\t\t\t%s\n"
		"version\t\t\t%s\n"
		"architecture\tany\n"
		"summary\t\t\t\"Renga harness test package\"\n"
		"description\t\t\"Only used by the pkg_autoremove test.\"\n"
		"packager\t\t\"Renga harness <harness@renga.invalid>\"\n"
		"vendor\t\t\t\"Renga harness test\"\n"
		"copyrights\t\t\"2026 Renga contributors\"\n"
		"licenses\t\t\"MIT\"\n"
		"provides {\n\t%s = %s\n}\n"
		"%s\n",
		name, version, name, providedVersion.c_str(), extra);
	if (!write_file(content + "/.PackageInfo", text)) {
		error = "cannot write .PackageInfo";
		return false;
	}

	std::string path = directory + "/" + name + "-" + version + "-any.hpkg";
	if (run("package create -q -C " + content + " " + path, output) != 0) {
		error = std::string("package create ") + name + ": " + output;
		return false;
	}
	return true;
}


//!	(Re)creates the repository from \a files, its cache and configuration.
static bool
make_repository(const std::vector<std::string>& files, std::string& error)
{
	std::string dir = std::string(kWorkDir) + "/" + kRepository;
	char text[1024];
	snprintf(text, sizeof(text),
		"name %s\n"
		"vendor \"Renga harness test\"\n"
		"summary \"pkg_autoremove test repository\"\n"
		"priority 1\n"
		"baseurl file://%s\n"
		"identifier %s\n"
		"architecture x86_64\n",
		kRepository, dir.c_str(), kIdentifier);
	if (!write_file(dir + "/repo.info", text)) {
		error = "cannot write repo.info";
		return false;
	}
	std::string list;
	for (size_t i = 0; i < files.size(); i++)
		list += " " + files[i];
	std::string output;
	if (run("cd " + dir + " && rm -f repo repo.sha256 && package_repo create "
			"-q repo.info" + list + " && sha256sum repo | cut -d' ' -f1 "
			"> repo.sha256", output) != 0) {
		error = "package_repo create: " + output;
		return false;
	}
	if (run(std::string("mkdir -p ") + kCacheDir + " && cp " + dir + "/repo "
			+ kCacheDir + "/" + kRepository, output) != 0) {
		error = "cache: " + output;
		return false;
	}

	snprintf(text, sizeof(text),
		"cfgversion=2\n"
		"baseurl=file://%s\n"
		"identifier=%s\n"
		"url=%s\n"
		"priority=1\n",
		dir.c_str(), kIdentifier, kIdentifier);
	if (!write_file(std::string(kConfigDir) + "/" + kRepository, text)) {
		error = "cannot write config";
		return false;
	}
	return true;
}


static void
clean_up()
{
	std::string output;
	unlink(kSwitchFile);
	for (size_t i = 0; i < sizeof(kPackages) / sizeof(kPackages[0]); i++) {
		run(std::string("pkgman unhold ") + kPackages[i], output);
		if (installed(kPackages[i]))
			run(std::string("pkgman uninstall -y ") + kPackages[i], output);
	}
	run(std::string("rm -rf ") + kWorkDir + " " + kConfigDir + "/"
		+ kRepository + " " + kCacheDir + "/" + kRepository, output);
	run(std::string("if [ -d ") + kSavedConfigs + " ]; then mv "
		+ kSavedConfigs + "/* " + kConfigDir + "/ 2>/dev/null; rmdir "
		+ kSavedConfigs + "; fi", output);
}


/*!	Installs \a name as a step the following checks depend on. A failure is
	reported as a check of its own, with what pkgman printed, so that it isn't
	mistaken for a fault in what the following checks look at.
*/
static bool
set_up_install(const char* name, const char* version)
{
	std::string output;
	int status = run(std::string("pkgman install -y -R ") + name, output);
	bool ok = status == 0 && active(name, version);
	if (!ok) {
		report((std::string("setup.install_") + name).c_str(), false,
			"exit %d, %s; %s", status, active(name, version) ? "in" : "missing",
			excerpt(output, 600).c_str());
	}
	return ok;
}


static void
test_autoremove()
{
	std::string output;

	int status = run("pkgman install -y -R cetestaapp", output);
	report("install.records_auto", status == 0 && active("cetestaapp", "1-1")
			&& active("cetestalib", "1-1") && listed(kAutoFile, "cetestalib")
			&& !listed(kAutoFile, "cetestaapp"),
		"exit %d, app %s, lib %s, list: \"%s\"; %s", status,
		active("cetestaapp", "1-1") ? "in" : "missing",
		active("cetestalib", "1-1") ? "in" : "missing",
		excerpt(read_file(kAutoFile), 120).c_str(), excerpt(output).c_str());

	status = run("pkgman uninstall -y cetestaapp", output);
	report("uninstall.removes_unneeded", status == 0
			&& !installed("cetestaapp") && !installed("cetestalib")
			&& !listed(kAutoFile, "cetestalib"),
		"exit %d, app %s, lib %s, lib %s; %s", status,
		installed("cetestaapp") ? "still in" : "gone",
		installed("cetestalib") ? "still in" : "gone",
		listed(kAutoFile, "cetestalib") ? "still listed" : "not listed",
		excerpt(output).c_str());

	set_up_install("cetestalib2", "1-1");
	set_up_install("cetestaapp2", "1-1");
	status = run("pkgman uninstall -y cetestaapp2", output);
	report("uninstall.keeps_explicit", status == 0
			&& !installed("cetestaapp2") && active("cetestalib2", "1-1")
			&& !listed(kAutoFile, "cetestalib2"),
		"exit %d, app2 %s, lib2 %s; %s", status,
		installed("cetestaapp2") ? "still in" : "gone",
		installed("cetestalib2") ? "kept" : "removed",
		excerpt(output).c_str());

	write_file(kSwitchFile, "on_uninstall off\n");
	set_up_install("cetestaapp", "1-1");
	status = run("pkgman uninstall -y cetestaapp", output);
	report("switch_off.keeps", status == 0 && !installed("cetestaapp")
			&& active("cetestalib", "1-1") && listed(kAutoFile, "cetestalib"),
		"exit %d, lib %s, %s; %s", status,
		installed("cetestalib") ? "kept" : "removed",
		listed(kAutoFile, "cetestalib") ? "listed" : "not listed",
		excerpt(output).c_str());
	unlink(kSwitchFile);

	status = run("pkgman autoremove -y", output);
	report("autoremove.removes", status == 0 && !installed("cetestalib")
			&& active("cetestalib2", "1-1"),
		"exit %d, lib %s, explicit lib2 %s; %s", status,
		installed("cetestalib") ? "still in" : "removed",
		installed("cetestalib2") ? "kept" : "removed",
		excerpt(output).c_str());

	set_up_install("cetestakeep", "1-1");
	int markStatus = run("pkgman mark-auto cetestakeep", output);
	status = run("pkgman autoremove -y", output);
	report("mark_auto.autoremove", markStatus == 0 && status == 0
			&& !installed("cetestakeep") && active("cetestalib2", "1-1"),
		"mark-auto exit %d, autoremove exit %d, cetestakeep %s; %s",
		markStatus, status, installed("cetestakeep") ? "still in" : "removed",
		excerpt(output).c_str());
}


/*!	package_daemon handles the node monitor events of the packages directory
	0.5 s after the last one, as a job, and refuses commits meanwhile. Many
	package files that come and go make that job long enough for the commit
	of an install to arrive during it. (Empty files, gone again before the
	daemon looks, so nothing is ever activated.)
*/
static void
test_busy()
{
	std::string output;
	const int kFiles = 150;
	for (int i = 0; i < kFiles; i++) {
		char path[B_PATH_NAME_LENGTH];
		snprintf(path, sizeof(path), "%s/cetestbusy%d-1-1-any.hpkg",
			kSystemPackages, i);
		write_file(path, "");
		unlink(path);
	}
	// the job starts 0.5 s after the last event and takes about a second;
	// pkgman needs less than 0.1 s to get to its commit
	usleep(800000);

	int status = run("pkgman install -y -R cetestakeep", output);
	report("busy.install_waits", status == 0 && active("cetestakeep", "1-1"),
		"exit %d, cetestakeep %s; %s", status,
		active("cetestakeep", "1-1") ? "in" : "missing",
		excerpt(output, 400).c_str());
	run("pkgman uninstall -y cetestakeep", output);
}


static void
test_hold(std::vector<std::string> files)
{
	std::string output;
	std::string error;

	set_up_install("cetestahold", "1-1");
	int status = run("pkgman hold cetestahold", output);
	std::string list;
	run("pkgman hold", list);
	report("hold.lists", status == 0 && listed(kHeldFile, "cetestahold")
			&& list.find("cetestahold") != std::string::npos,
		"hold exit %d, file %s; list: %s", status,
		listed(kHeldFile, "cetestahold") ? "has it" : "lacks it",
		excerpt(list, 120).c_str());

	// the repository now offers -2-1 instead
	for (size_t i = 0; i < files.size(); i++) {
		if (files[i] == package_directory() + "/cetestahold-1-1-any.hpkg")
			files[i] = package_directory() + "/cetestahold-2-1-any.hpkg";
	}
	if (!make_package("cetestahold", "2-1", "", error)
		|| !make_repository(files, error)) {
		report("hold.update_kept", false, "setup: %s", error.c_str());
		return;
	}

	status = run("pkgman update -y -R", output);
	report("hold.update_kept", active("cetestahold", "1-1")
			&& !active("cetestahold", "2-1"),
		"pkgman update -y -R: exit %d, %s; %s", status,
		active("cetestahold", "1-1") ? "1-1 kept" : "1-1 replaced",
		excerpt(output).c_str());

	status = run("pkgman full-sync -y -R", output);
	report("hold.full_sync_kept", active("cetestahold", "1-1"),
		"pkgman full-sync -y -R (CETestAuto only): exit %d, %s; %s", status,
		active("cetestahold", "1-1") ? "1-1 kept" : "1-1 gone",
		excerpt(output).c_str());

	int unholdStatus = run("pkgman unhold cetestahold", output);
	status = run("pkgman update -y -R cetestahold", output);
	report("unhold.updates", unholdStatus == 0 && status == 0
			&& active("cetestahold", "2-1")
			&& !listed(kHeldFile, "cetestahold"),
		"unhold exit %d, update exit %d, %s; %s", unholdStatus, status,
		active("cetestahold", "2-1") ? "2-1 in" : "2-1 missing",
		excerpt(output).c_str());
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	clean_up();
	std::string output;
	std::string error;
	run(std::string("mkdir -p ") + kSavedConfigs + " && cd " + kConfigDir
		+ " && for f in *; do case $f in " + kRepository + ") ;; *) mv \"$f\" "
		+ kSavedConfigs + "/ ;; esac; done", output);

	struct { const char* name; const char* extra; } packages[] = {
		{ "cetestalib", "" },
		{ "cetestaapp", "requires {\n\tcetestalib\n}" },
		{ "cetestalib2", "" },
		{ "cetestaapp2", "requires {\n\tcetestalib2\n}" },
		{ "cetestakeep", "" },
		{ "cetestahold", "" },
	};
	std::vector<std::string> files;
	bool ok = true;
	for (size_t i = 0; ok && i < sizeof(packages) / sizeof(packages[0]);
			i++) {
		ok = make_package(packages[i].name, "1-1", packages[i].extra, error);
		files.push_back(package_directory() + "/" + packages[i].name
			+ "-1-1-any.hpkg");
	}
	if (ok)
		ok = make_repository(files, error);

	if (!ok) {
		report("setup", false, "%s", error.c_str());
	} else {
		test_autoremove();
		test_busy();
		test_hold(files);
	}

	clean_up();
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	fflush(stdout);
	return sFailures == 0 ? 0 : 1;
}

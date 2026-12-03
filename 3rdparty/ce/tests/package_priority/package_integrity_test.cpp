/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test (maintainer direction M-3, batch 17): pkgman and the
	package repositories must never replace Renga's own work. A Renga image
	configures three repositories: Renga (Techniix/RengaPorts, vendor
	"Techniix"), HaikuPorts and Haiku. Renga's system packages (haiku,
	haiku_devel, haiku_loader, renga_wayland, ... built from this tree, their
	versions carry an "hrev") and Renga's builds of ports (vendor
	"Techniix": libsdl3, libsdl2, libglvnd, mesa, ...) must survive
	"pkgman full-sync", "pkgman update" and installing HaikuPorts packages
	that depend on them.

	Every run of a renga-* image (second phase, no network):

	  priorities   the configured priorities: Renga 1, HaikuPorts 2,
	               Haiku 2 or not configured (BPackageRoster, as pkgman
	               reads them)
	  migration    the boot job x-vnd.Renga-repository_migration ran: no
	               config or cache of Haiku's repository (a
	               --package-integrity run plants them, and a user's
	               repository that must stay)
	  image_pins   the image ships Renga's haikuwebkit 1.10.0-103, libsdl3
	               and libsdl2 (vendor Techniix), and sqlite 3.53.4.0, lcms
	               2.20 and libpng16 1.6.59 (HaikuPorts' current), which
	               haikuwebkit 1.10.0-103 needs; Renga's ffmpeg6
	               6.1.6-101 (vendor Techniix) with libiconv 1.19.1,
	               xz_utils 5.8.4 and openjpeg 2.5.4, which it needs

	Only in a "ce-test.py --package-integrity" run (the flag file below;
	QEMU's user-mode network), once both servers resolve:

	  refresh               pkgman refresh
	  full_sync.system, full_sync.techniix
	  update.system, update.techniix
	                        the plans of "pkgman full-sync" and "pkgman
	                        update", each answered "no" (nothing changes):
	                        a Renga package (RengaBoundary::IsRengaPackage(),
	                        the package boundary's rule, M-4; ".system" for
	                        those this tree built, ".techniix" for the
	                        others) may only be upgraded to a newer version
	                        from the Renga repository; a downgrade, a change
	                        from another repository or an uninstallation
	                        fails. A solver problem fails too (the plan
	                        cannot be read). pkgman's origin suffixes
	                        ("[Renga -> Renga]") are ignored by the parser.
	  install_plan          "pkgman install sdl2_gfx" (HaikuPorts; needs
	                        libSDL2) plans only sdl2_gfx itself
	  install               the install, applied
	  update_named          "pkgman update libsdl3 libsdl2" leaves both
	                        unchanged or upgrades them from Renga only
	  kept                  afterwards every Renga package that was active
	                        is still active, same vendor and version or
	                        newer from Renga

	The plans are copied to the serial log ("CE-INFO <name> plan: ...").
	Output format: see 3rdparty/ce/README.md.
*/


#include <errno.h>
#include <netdb.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <map>
#include <string>
#include <vector>

#include <OS.h>
#include <StringList.h>

#include <package/PackageInfo.h>
#include <package/PackageInfoSet.h>
#include <package/PackageRoster.h>
#include <package/PackageVersion.h>
#include <package/RepositoryCache.h>
#include <package/RepositoryConfig.h>
#include <package/RepositoryInfo.h>
#include <package/manager/RengaBoundary.h>


#define SUITE "pkg_integrity"

using namespace BPackageKit;
using BPackageKit::BPrivate::RengaBoundary;

static const char* kFlagFile
	= "/boot/system/non-packaged/data/ce-harness/package-integrity";
static const char* kHosts[] = { "techniix.github.io", "eu.hpkg.haiku-os.org" };
static const char* kRengaRepository = "Renga";
static const char* kRengaVendor = "Techniix";
// A HaikuPorts package that needs libSDL2 (Renga's libsdl2 provides it)
// and nothing else the image lacks: about 40 KB.
static const char* kDependent = "sdl2_gfx";

static int sFailures = 0;
// The repository caches the plans were made from ("<name>:<sha256 prefix>"),
// in the plan checks' details: tells a change on a server (HaikuPorts
// publishing a new build) from a regression in Renga.
static std::string sRepositories;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[1000];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);

	// One line per check, whatever the detail holds.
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


static std::string
trimmed(std::string text)
{
	while (!text.empty() && strchr(" \n\r\t", text.back()) != NULL)
		text.pop_back();
	size_t start = 0;
	while (start < text.size() && strchr(" \n\r\t", text[start]) != NULL)
		start++;
	return text.substr(start);
}


static std::string
read_text(const char* path)
{
	std::string text;
	FILE* file = fopen(path, "r");
	if (file == NULL)
		return text;
	char buffer[4096];
	size_t length;
	while ((length = fread(buffer, 1, sizeof(buffer), file)) > 0)
		text.append(buffer, length);
	fclose(file);
	return text;
}


static void
write_text(const char* path, const std::string& text)
{
	FILE* file = fopen(path, "w");
	if (file == NULL)
		return;
	fwrite(text.data(), 1, text.size(), file);
	fclose(file);
}


// pkgman asks again on every line it cannot read, and at the end of its
// input it repeats a yes/no question for ever: a command whose output
// passes this size is stopped like one that ran out of time.
static const off_t kMaxOutput = 256 * 1024;


/*!	Runs \a command with sh, stdout and stderr to \a outputPath, stdin from
	\a input (written to a file first). Kills it after \a timeout seconds,
	or once its output passes kMaxOutput.
	Prints a CE-INFO line every 15 s (the harness takes 90 s of serial
	silence for a hang). Returns its exit status, 128 + the signal, or -1
	for the timeout.
*/
static int
run_command(const std::string& command, const std::string& input,
	std::string& _output, int timeout)
{
	const char* inputPath = "/tmp/ce-pkg-integrity.in";
	const char* outputPath = "/tmp/ce-pkg-integrity.out";
	write_text(inputPath, input);

	pid_t child = fork();
	if (child < 0)
		return -2;
	if (child == 0) {
		setpgid(0, 0);
		freopen(inputPath, "r", stdin);
		freopen(outputPath, "w", stdout);
		dup2(fileno(stdout), fileno(stderr));
		execl("/bin/sh", "sh", "-c", command.c_str(), (char*)NULL);
		_exit(127);
	}
	bigtime_t start = system_time();
	bigtime_t last = start;
	bigtime_t deadline = start + (bigtime_t)timeout * 1000000;
	int status = 0;
	bool timedOut = false;
	while (true) {
		pid_t done = waitpid(child, &status, WNOHANG);
		if (done == child)
			break;
		bigtime_t now = system_time();
		if (now - last > 15000000) {
			last = now;
			printf("CE-INFO package_integrity_test: running \"%s\", %.0f s\n",
				command.c_str(), (now - start) / 1e6);
			fflush(stdout);
		}
		struct stat outputStat;
		bool runaway = stat(outputPath, &outputStat) == 0
			&& outputStat.st_size > kMaxOutput;
		if (runaway) {
			printf("CE-INFO package_integrity_test: \"%s\" stopped: more "
				"than %d KB of output (a question it keeps asking)\n",
				command.c_str(), (int)(kMaxOutput / 1024));
			fflush(stdout);
		}
		if (now > deadline || runaway) {
			kill(-child, SIGKILL);
			kill(child, SIGKILL);
			waitpid(child, &status, 0);
			timedOut = true;
			break;
		}
		snooze(200000);
	}
	_output = read_text(outputPath);
	if (timedOut)
		return -1;
	if (WIFEXITED(status))
		return WEXITSTATUS(status);
	if (WIFSIGNALED(status))
		return 128 + WTERMSIG(status);
	return -3;
}


static void
log_lines(const std::string& label, const std::string& text, int maxLines)
{
	size_t start = 0;
	int count = 0;
	while (start < text.size() && count < maxLines) {
		size_t end = text.find('\n', start);
		if (end == std::string::npos)
			end = text.size();
		std::string line = text.substr(start, end - start);
		if (!trimmed(line).empty()) {
			printf("CE-INFO %s: %s\n", label.c_str(), line.c_str());
			count++;
		}
		start = end + 1;
	}
	if (start < text.size())
		printf("CE-INFO %s: ... (%d lines shown)\n", label.c_str(), maxLines);
	fflush(stdout);
}


// #pragma mark - the configured repositories


static void
check_priorities()
{
	BPackageRoster roster;
	BStringList names;
	if (roster.GetRepositoryNames(names) != B_OK) {
		report("priorities", false, "no repository configurations");
		return;
	}
	std::map<std::string, int> priorities;
	std::string found;
	for (int32 i = 0; i < names.CountStrings(); i++) {
		BRepositoryConfig config;
		if (roster.GetRepositoryConfig(names.StringAt(i), &config) != B_OK)
			continue;
		priorities[config.Name().String()] = config.Priority();
		BRepositoryCache cache;
		std::string vendor = "no cache";
		if (roster.GetRepositoryCache(names.StringAt(i), &cache) == B_OK)
			vendor = cache.Info().Vendor().String();
		char line[200];
		snprintf(line, sizeof(line), "%s=%d (%s) ", config.Name().String(),
			config.Priority(), vendor.c_str());
		found += line;
	}
	// Haiku's own repository may also be left out (its packages are all
	// built from this tree, so Renga images need none of them).
	struct Wanted { const char* name; int priority; bool optional; };
	static const Wanted kWanted[] = {
		{ "Renga", 1, false }, { "HaikuPorts", 2, false },
		{ "Haiku", 2, true } };
	std::string wrong;
	for (const Wanted& wanted : kWanted) {
		std::map<std::string, int>::iterator it = priorities.find(wanted.name);
		if (it == priorities.end() ? !wanted.optional
				: it->second != wanted.priority) {
			wrong += std::string(wanted.name) + " ";
		}
	}
	report("priorities", wrong.empty(), "%s%s", trimmed(found).c_str(),
		wrong.empty() ? "" : (" (wrong or missing: " + trimmed(wrong)
			+ "; want Renga 1, HaikuPorts 2, Haiku 2 or none)").c_str());
}


// #pragma mark - the repository migration


static bool
exists(const char* path)
{
	struct stat st;
	return stat(path, &st) == 0;
}


/*!	The boot job x-vnd.Renga-repository_migration (the haiku package's
	/boot/system/boot/RengaRepositoryMigration) has run: its marker exists
	and Haiku's repository is not configured. In a --package-integrity run
	the harness planted Haiku's config and cache and a user's repository
	("CEUserRepository"): the first two must be gone, the user's kept, and
	the log must say so. The user's repository (unreachable) is removed
	here afterwards, before the pkgman checks.
*/
static void
check_migration(bool planted)
{
	const char* marker = "/boot/system/settings/renga/haiku-repository-migrated";
	const char* haikuConfig
		= "/boot/system/settings/package-repositories/Haiku";
	const char* haikuCache = "/boot/system/cache/package-repositories/Haiku";
	const char* userConfig
		= "/boot/system/settings/package-repositories/CEUserRepository";
	const char* rengaConfig
		= "/boot/system/settings/package-repositories/Renga";
	const char* portsConfig
		= "/boot/system/settings/package-repositories/HaikuPorts";
	// A read-only boot volume (a CD) keeps whatever the image has: the job
	// cannot write its marker there, and there is nothing to migrate.
	if (access("/boot/system/settings", W_OK) != 0) {
		report("migration", true, "skipped: /boot is not writable (%s)",
			strerror(errno));
		return;
	}
	std::string log = trimmed(read_text(
		"/boot/system/var/log/renga-repository-migration.log"));
	std::string bad;
	if (!exists(marker))
		bad += "no marker; ";
	if (exists(haikuConfig))
		bad += "Haiku config still there; ";
	if (exists(haikuCache))
		bad += "Haiku cache still there; ";
	if (!exists(rengaConfig) || !exists(portsConfig))
		bad += "Renga or HaikuPorts config gone; ";
	if (planted) {
		if (!exists(userConfig))
			bad += "the user's repository was removed; ";
		if (log.find("removed Haiku's repository") == std::string::npos)
			bad += "no removal logged; ";
	}
	report("migration", bad.empty(), "%s%s; log: %s",
		planted ? "planted Haiku config, cache and a user repository"
			: "fresh image",
		bad.empty() ? ", as expected" : (": " + trimmed(bad)).c_str(),
		log.empty() ? "(none)" : log.c_str());
	if (planted)
		unlink(userConfig);
}


// #pragma mark - installed packages


struct Installed {
	std::string version;
	std::string vendor;
	bool renga;			// RengaBoundary::IsRengaPackage()
	bool builtHere;		// packager "The Haiku build system"
};


static std::map<std::string, Installed>
active_packages()
{
	std::map<std::string, Installed> packages;
	BPackageInfoSet infos;
	BPackageRoster roster;
	if (roster.GetActivePackages(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM,
			infos) != B_OK)
		return packages;
	BPackageInfoSet::Iterator it = infos.GetIterator();
	while (const BPackageInfo* info = it.Next()) {
		Installed& installed = packages[info->Name().String()];
		installed.version = info->Version().ToString().String();
		installed.vendor = info->Vendor().String();
		installed.renga = RengaBoundary::IsRengaPackage(*info);
		installed.builtHere
			= info->Packager() == RengaBoundary::kBuildSystemPackager;
	}
	return packages;
}


/*!	Protected: a Renga package, by the package boundary's own rule
	(RengaBoundary::IsRengaPackage(): the renga_package marker, or the
	transition rule), so that this test and the guard in libpackage agree.
	Until PR 2 of M-4 it was "an hrev in the version or vendor Techniix".
*/
static bool
is_protected(const Installed& installed)
{
	return installed.renga;
}


//! Renga's system packages: Renga packages this tree built.
static bool
is_system(const Installed& installed)
{
	return is_protected(installed) && installed.builtHere;
}


//! < 0: \a a is older than \a b. 0 also when a version cannot be parsed.
static int
compare_versions(const std::string& a, const std::string& b)
{
	BPackageVersion first;
	BPackageVersion second;
	if (first.SetTo(a.c_str(), true) != B_OK
		|| second.SetTo(b.c_str(), true) != B_OK)
		return 0;
	return first.Compare(second);
}


/*!	The Renga builds the image ships in place of HaikuPorts' (pinned in
	3rdparty/ce/Jamfile and build/jam/repositories), with what they need
	that upstream's package list has older.
*/
static void
check_image_pins()
{
	struct Pin { const char* name; const char* version; const char* vendor; };
	static const Pin kPins[] = {
		{ "haikuwebkit", "1.10.0-103", kRengaVendor },
		{ "libsdl3", "3.4.16-107", kRengaVendor },
		{ "libsdl2", "2.32.74-101", kRengaVendor },
		{ "sqlite", "3.53.4.0-1", NULL },
		{ "lcms", "2.20-1", NULL },
		{ "libpng16", "1.6.59-1", NULL },
		{ "ffmpeg6", "6.1.6-101", kRengaVendor },
		{ "libiconv", "1.19.1-1", NULL },
		{ "xz_utils", "5.8.4-1", NULL },
		{ "openjpeg", "2.5.4-1", NULL },
	};
	std::map<std::string, Installed> packages = active_packages();
	std::string found;
	std::string wrong;
	for (const Pin& pin : kPins) {
		std::map<std::string, Installed>::iterator it
			= packages.find(pin.name);
		std::string what = it == packages.end() ? std::string("none")
			: it->second.version + " (" + it->second.vendor + ")";
		found += std::string(pin.name) + "-" + what + " ";
		if (it == packages.end() || it->second.version != pin.version
			|| (pin.vendor != NULL && it->second.vendor != pin.vendor)) {
			wrong += std::string(pin.name) + " (want " + pin.version
				+ (pin.vendor != NULL ? std::string(", ") + pin.vendor : "")
				+ ") ";
		}
	}
	report("image_pins", wrong.empty(), "%s%s", trimmed(found).c_str(),
		wrong.empty() ? "" : ("; wrong: " + trimmed(wrong)).c_str());
}


// #pragma mark - plans


struct Change {
	std::string kind;		// "upgrade", "install" or "uninstall"
	std::string name;
	std::string from;		// upgrade: the installed version
	std::string to;			// upgrade, install: the new version
	std::string repository;
	std::string line;
};


/*!	"name-version" as pkgman prints it: the version starts after the last
	'-' that is followed by a digit or 'r' and comes before the revision
	part, so split at the second '-' from the end ("<name>-<ver>-<rev>").
*/
static void
split_versioned(const std::string& text, std::string& _name,
	std::string& _version)
{
	size_t revision = text.rfind('-');
	size_t version = revision == std::string::npos || revision == 0
		? std::string::npos : text.rfind('-', revision - 1);
	if (version == std::string::npos) {
		_name = text;
		_version = "";
		return;
	}
	_name = text.substr(0, version);
	_version = text.substr(version + 1);
}


/*!	The changes of a plan. Every line that names a "package" must be one
	of pkgman's three forms; any other is added to \a _unparsed, so that a
	changed output format fails the checks instead of hiding changes.
*/
static std::vector<Change>
parse_plan(const std::string& plan, std::string& _unparsed)
{
	_unparsed = "";
	std::vector<Change> changes;
	size_t start = 0;
	while (start < plan.size()) {
		size_t end = plan.find('\n', start);
		if (end == std::string::npos)
			end = plan.size();
		std::string line = trimmed(plan.substr(start, end - start));
		start = end + 1;

		Change change;
		change.line = line;
		char a[256], b[256], c[256];
		if (sscanf(line.c_str(), "upgrade package %255s to %255s from "
				"repository %255s", a, b, c) == 3) {
			change.kind = "upgrade";
			split_versioned(a, change.name, change.from);
			change.to = b;
			change.repository = c;
		} else if (sscanf(line.c_str(), "upgrade package %255s to %255s from "
				"%255s", a, b, c) == 3) {
			change.kind = "upgrade";
			split_versioned(a, change.name, change.from);
			change.to = b;
			change.repository = c;
		} else if (sscanf(line.c_str(), "install package %255s from "
				"repository %255s", a, c) == 2) {
			change.kind = "install";
			split_versioned(a, change.name, change.to);
			change.repository = c;
		} else if (sscanf(line.c_str(), "uninstall package %255s", a) == 1) {
			change.kind = "uninstall";
			split_versioned(a, change.name, change.from);
		} else {
			if (line.find(" package ") != std::string::npos
				|| line.find("package ") == 0)
				_unparsed += line + "; ";
			continue;
		}
		changes.push_back(change);
	}
	return changes;
}


/*!	Runs \a command answering "no" (and "q" at a solver problem): nothing
	changes. Returns whether a plan was printed; \a _plan is its text
	("The following changes ..." up to the question), \a _output all of it.
*/
static bool
read_plan(const std::string& command, const char* label, std::string& _plan,
	std::string& _output)
{
	int status = run_command(command, "q\nno\n", _output, 300);
	size_t planStart = _output.find("The following changes will be made:");
	if (planStart == std::string::npos) {
		_plan = "";
		bool nothing = _output.find("Nothing to do") != std::string::npos;
		printf("CE-INFO %s: \"%s\" exited with %d, %s\n", label,
			command.c_str(), status, nothing ? "nothing to do" : "no plan");
		log_lines(std::string(label) + " output", _output, 80);
		return nothing;
	}
	_plan = _output.substr(planStart);
	_plan = _plan.substr(0, _plan.find("Continue?"));
	log_lines(std::string(label) + " plan", _plan, 200);
	return true;
}


/*!	The full-sync and update checks of one plan: "<label>.system" and
	"<label>.techniix".
*/
static void
check_plan(const char* label, const std::string& command,
	const std::map<std::string, Installed>& installed)
{
	std::string plan;
	std::string output;
	bool planned = read_plan(command, label, plan, output);
	std::string system = std::string(label) + ".system";
	std::string techniix = std::string(label) + ".techniix";
	if (!planned) {
		std::string problem;
		size_t position = output.find("problem 1: ");
		if (position != std::string::npos)
			problem = output.substr(position, output.find('\n', position)
				- position);
		// What each solution of the first problem would plan (a user
		// picks one): copied to the serial log, still answered "no".
		int solutions = 0;
		while (output.find("  solution " + std::to_string(solutions + 1)
				+ ":") != std::string::npos && solutions < 4)
			solutions++;
		for (int k = 1; k <= solutions; k++) {
			std::string answered;
			run_command(command, std::to_string(k) + "\nq\nno\n", answered,
				300);
			std::string tag = std::string(label) + " solution "
				+ std::to_string(k);
			size_t start = answered.find("The following changes will be made:");
			if (start == std::string::npos) {
				size_t next = answered.find("problem ",
					answered.find("select ["));
				printf("CE-INFO %s: no plan%s%s\n", tag.c_str(),
					next == std::string::npos ? "" : ", then: ",
					next == std::string::npos ? "" : answered.substr(next,
						answered.find('\n', next) - next).c_str());
				continue;
			}
			std::string solutionPlan = answered.substr(start);
			solutionPlan = solutionPlan.substr(0, solutionPlan.find("Continue?"));
			log_lines(tag + " plan", solutionPlan, 200);
		}
		report(system.c_str(), false, "no plan: %s [%s]",
			problem.empty() ? "pkgman failed" : problem.c_str(),
			sRepositories.c_str());
		report(techniix.c_str(), false, "no plan");
		return;
	}

	std::string unparsed;
	std::vector<Change> changes = parse_plan(plan, unparsed);
	std::string systemBad;
	if (!unparsed.empty())
		systemBad += "lines not understood: " + unparsed;
	std::string techniixBad;
	int systemSeen = 0;
	int techniixSeen = 0;
	for (const Change& change : changes) {
		std::map<std::string, Installed>::const_iterator it
			= installed.find(change.name);
		if (it == installed.end() || !is_protected(it->second))
			continue;
		bool systemPackage = is_system(it->second);
		(systemPackage ? systemSeen : techniixSeen)++;
		bool ok = change.kind == "upgrade"
			&& change.repository == kRengaRepository
			&& compare_versions(change.to, it->second.version) > 0;
		if (ok)
			continue;
		std::string what = change.name + "-" + it->second.version + " ("
			+ it->second.vendor + "): ";
		if (change.kind == "uninstall")
			what += "uninstalled";
		else if (compare_versions(change.to, it->second.version) < 0)
			what += "downgraded to " + change.to + " from "
				+ change.repository;
		else if (change.repository != kRengaRepository)
			what += "replaced by " + change.to + " from " + change.repository;
		else
			what += change.line;
		(systemPackage ? systemBad : techniixBad) += what + "; ";
	}
	report(system.c_str(), systemBad.empty(), "%d change(s) planned, %d of "
		"system packages%s%s [%s]", (int)changes.size(), systemSeen,
		systemBad.empty() ? ", all newer from Renga or none" : ": ",
		trimmed(systemBad).c_str(), sRepositories.c_str());
	report(techniix.c_str(), techniixBad.empty(), "%d of Techniix "
		"packages%s%s", techniixSeen,
		techniixBad.empty() ? ", all newer from Renga or none" : ": ",
		trimmed(techniixBad).c_str());
}


static bool
wait_for_network()
{
	bigtime_t start = system_time();
	bigtime_t last = start;
	for (const char* host : kHosts) {
		while (true) {
			struct addrinfo* result = NULL;
			if (getaddrinfo(host, "443", NULL, &result) == 0) {
				freeaddrinfo(result);
				break;
			}
			if (system_time() - start > 180000000) {
				report("network", false, "%s did not resolve in 180 s", host);
				return false;
			}
			if (system_time() - last > 15000000) {
				last = system_time();
				printf("CE-INFO package_integrity_test: waiting for %s, "
					"%.0f s\n", host, (last - start) / 1e6);
				fflush(stdout);
			}
			snooze(1000000);
		}
	}
	report("network", true, "both servers resolve after %.0f s",
		(system_time() - start) / 1e6);
	return true;
}


static void
log_protected(const std::map<std::string, Installed>& installed)
{
	std::string line;
	for (const auto& entry : installed) {
		if (!is_protected(entry.second))
			continue;
		line += entry.first + "-" + entry.second.version + " ("
			+ entry.second.vendor + ") ";
	}
	printf("CE-INFO protected packages: %s\n", trimmed(line).c_str());
	fflush(stdout);
}


/*!	After the install and the named update: every protected package is
	still active, with its vendor, at its version or newer from Renga.
*/
static void
check_kept(const std::map<std::string, Installed>& before)
{
	std::map<std::string, Installed> after = active_packages();
	std::string bad;
	int count = 0;
	for (const auto& entry : before) {
		if (!is_protected(entry.second))
			continue;
		count++;
		std::map<std::string, Installed>::iterator it
			= after.find(entry.first);
		if (it == after.end()) {
			bad += entry.first + " gone; ";
			continue;
		}
		if (it->second.vendor != entry.second.vendor
			|| compare_versions(it->second.version, entry.second.version)
				< 0) {
			bad += entry.first + "-" + entry.second.version + " ("
				+ entry.second.vendor + ") now " + it->second.version + " ("
				+ it->second.vendor + "); ";
		}
	}
	std::map<std::string, Installed>::iterator sdl2 = after.find("libsdl2");
	std::string detail = sdl2 == after.end() ? "libsdl2 not active"
		: "libsdl2-" + sdl2->second.version + " (" + sdl2->second.vendor
			+ ")";
	report("kept", bad.empty() && count > 0, "%d protected package(s), %s%s%s",
		count, detail.c_str(), bad.empty() ? "" : "; changed: ",
		trimmed(bad).c_str());
}


int
main()
{
	check_priorities();
	check_image_pins();

	struct stat st;
	bool networkRun = stat(kFlagFile, &st) == 0;
	check_migration(networkRun);
	if (!networkRun) {
		printf("CE-INFO package_integrity_test: the pkgman checks only run "
			"with \"ce-test.py --package-integrity\" (network)\n");
		return sFailures > 0 ? 1 : 0;
	}

	if (!wait_for_network())
		return 1;

	std::string output;
	bigtime_t start = system_time();
	int status = run_command("pkgman refresh", "", output, 900);
	report("refresh", status == 0, "pkgman refresh exit %d, %.0f s", status,
		(system_time() - start) / 1e6);
	if (status != 0) {
		log_lines("refresh", output, 40);
		return 1;
	}
	run_command("pkgman list-repos -v", "", output, 120);
	log_lines("list-repos", output, 40);
	run_command("cd /boot/system/cache/package-repositories && sha256sum *",
		"", output, 120);
	{
		size_t start = 0;
		while (start < output.size()) {
			size_t end = output.find('\n', start);
			if (end == std::string::npos)
				end = output.size();
			std::string line = trimmed(output.substr(start, end - start));
			start = end + 1;
			size_t space = line.find(' ');
			if (space == std::string::npos || space < 12)
				continue;
			sRepositories += trimmed(line.substr(space)) + ":"
				+ line.substr(0, 12) + " ";
		}
		sRepositories = trimmed(sRepositories);
		printf("CE-INFO repository caches: %s\n", sRepositories.c_str());
		fflush(stdout);
	}

	std::map<std::string, Installed> installed = active_packages();
	log_protected(installed);

	// (b) the plans, nothing applied
	check_plan("full_sync", "pkgman full-sync", installed);
	check_plan("update", "pkgman update -R", installed);

	// (a) a HaikuPorts package that needs a Techniix one
	std::string plan;
	std::string command = std::string("pkgman install -R ") + kDependent;
	if (read_plan(command, "install", plan, output)) {
		std::string unparsed;
		std::vector<Change> changes = parse_plan(plan, unparsed);
		std::string other = unparsed.empty() ? ""
			: "lines not understood: " + unparsed;
		bool found = false;
		for (const Change& change : changes) {
			if (change.kind == "install" && change.name == kDependent)
				found = true;
			else
				other += change.line + "; ";
		}
		report("install_plan", found && other.empty(), "%s%s%s",
			found ? "installs " : "does not install ", kDependent,
			other.empty() ? ", nothing else"
				: (", also: " + trimmed(other)).c_str());
		start = system_time();
		status = run_command(std::string("pkgman install -R -y ") + kDependent,
			"", output, 900);
		log_lines("install", output.size() > 2000
			? output.substr(output.size() - 2000) : output, 30);
		std::map<std::string, Installed> now = active_packages();
		report("install", status == 0 && now.count(kDependent) > 0,
			"pkgman install -y %s exit %d, %.0f s, %s", kDependent, status,
			(system_time() - start) / 1e6,
			now.count(kDependent) > 0 ? "active" : "not active");
	} else
		report("install_plan", false, "no plan for %s", command.c_str());

	// "pkgman update libsdl3 libsdl2": nothing to do, or newer from Renga
	check_plan("update_named", "pkgman update -R libsdl3 libsdl2", installed);

	check_kept(installed);
	return sFailures > 0 ? 1 : 0;
}

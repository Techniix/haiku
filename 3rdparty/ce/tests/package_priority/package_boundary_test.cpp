/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test of the Renga package boundary in libpackage and pkgman
	(M-4, docs/design/renga-package-boundary.md, sections 2 to 4 and 7;
	PR 2, "Solver check and pkgman"). No network: the test builds its own
	packages and local repositories with the system's tools ("package
	create", "package_repo create"), as package_priority_test does, and
	configures them:

		CETestPorts       identifier with HaikuPorts' prefix, priority 2:
		                  cetestrenga-2-1 (vendor "Haiku Project"),
		                  cetestfree-2-1, cetestneeds-1-1 (requires
		                  cetestrenga >= 2), cetestnb-2-1 (provides
		                  lib:libcetestrenga, like the Renga package),
		                  cetestplain-2-1, haiku_datatranslators-r99-1 (a
		                  system package name on the image's list)
		CETestRengaRepo   identifier with Renga's prefix, priority 1, only
		                  for the allowed cases: cetestrenga-1-101 and
		                  cetestrv-1-100 (both marked)

	Installed from files first: cetestnb-1-1, cetestfree-1-1 and
	cetestplain-1-1 (foreign),
	then cetestrenga-1-100 (vendor Techniix, provides renga_package and
	lib:libcetestrenga): the Renga package the checks protect.

	Checks (section 7's table): update.renga_kept,
	update.others_still_updated, shadow.existing_update.allowed,
	update.system_package_kept, update.everything (a plain "pkgman update
	-y -R"), override.bare_needs_names, full_sync.renga_kept, install.foreign_file_refused,
	install.unsolvable_names_hidden, haikuporter.get_dependencies (exactly
	HaikuPorter's call, "pkgman install -y 'cetestrenga>=2'"), shadow.home,
	shadow.provides, override.foreign_name_does_not_unlock,
	shadow.system_package.allowed, override.names_only,
	origin.labels, renga_to_renga.allowed, override.replaces,
	foreign_to_renga.allowed, uninstall.allowed; PR 4 (restore point):
	override.restore_point (the note's reason line, renga-replaced, the
	replaced file in the old state, the label, pkgman's "Restore point:"
	line), override.restore_point.note_failure (a failing early note, by
	package_daemon's fault-injection file, refuses the transaction with
	nothing changed), override.restore_point.switch_off (with "guard off"
	a crossing is still labelled), override.restore_point.home (pkgman
	prints only the old state's path) and cleanup.keeps_restore_point (a
	clean-up with keep 1 after more home transactions leaves the labelled
	state; .note_lost: a labelled state whose note was emptied is still
	kept for its renga-replaced file); PR 5: cleanup.keep_n_restore_points
	(the settings file's keep_restore_points limits the labelled states
	kept), switch.off (the switch written as the preferences write it,
	off: the update takes the foreign build and warns). The image's
	repository
	configurations are moved aside while the test runs (and back in
	clean_up()), so only the test repositories are seen; updates name their
	packages, so the image's own packages are never touched; full-sync is
	answered "no".
	Everything the test creates is removed again. Output format: see
	3rdparty/ce/README.md.
*/


#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

#include <dirent.h>

#include <Job.h>
#include <package/CleanUpAdminDirectoryRequest.h>
#include <package/Context.h>
#include <package/InstallationLocationInfo.h>
#include <package/PackageRoster.h>

#include <boot_state.h>
#include <package/manager/RengaBoundary.h>


#define SUITE "pkg_boundary"

static const char* kWorkDir = "/tmp/ce-pkg-boundary";
static const char* kFilesDir = "/tmp/ce-pkg-boundary/files";
static const char* kSavedConfigs = "/tmp/ce-pkg-boundary-saved-configs";
static const char* kConfigDir = "/boot/system/settings/package-repositories";
static const char* kCacheDir = "/boot/system/cache/package-repositories";
static const char* kSystemPackages = "/boot/system/packages";
static const char* kHomePackages = "/boot/home/config/packages";
static const char* kSettingsFile = "/boot/system/settings/package-boundary";
static const char* kFaultFile = "/boot/system/packages/administrative/"
	"renga-test-fail-restore-point-note";
	// package_daemon's fault injection for the early restore point note

static const char* kPortsIdentifier
	= "tag:haikuports.org,2013:repositories/haikuports/ce-test/x86_64";
static const char* kRengaIdentifier
	= "tag:techniix.github.io,2026:RengaPorts/ce-test/x86_64";

static const char* kPackages[] = { "cetestrenga", "cetestfree", "cetestnb",
	"cetestneeds", "cetestshadow", "cetestsys", "cetestcmdpkg", "cetestrv",
	"cetestplain" };
	// never haiku_datatranslators: CETestPorts only offers one, which must
	// stay hidden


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
	std::string inputPath = "/tmp/ce-pkg-boundary.in";
	std::string outputPath = "/tmp/ce-pkg-boundary.out";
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
			printf("CE-INFO package_boundary_test: running \"%s\", %d s\n",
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


//! The first line of \a text that contains \a needle, or "".
static std::string
line_with(const std::string& text, const char* needle)
{
	size_t at = text.find(needle);
	if (at == std::string::npos)
		return "";
	size_t start = text.rfind('\n', at);
	start = start == std::string::npos ? 0 : start + 1;
	size_t end = text.find('\n', at);
	std::string line = text.substr(start,
		end == std::string::npos ? std::string::npos : end - start);
	while (!line.empty() && (line[0] == ' ' || line[0] == '\t'))
		line.erase(0, 1);
	return line;
}


static bool
contains(const std::string& text, const char* needle)
{
	return text.find(needle) != std::string::npos;
}


static int
count_of(const std::string& text, const char* needle)
{
	int count = 0;
	for (size_t at = text.find(needle); at != std::string::npos;
			at = text.find(needle, at + 1)) {
		count++;
	}
	return count;
}


//! A short excerpt of \a output for a check's detail.
static std::string
excerpt(const std::string& output, size_t length = 300)
{
	std::string text = output.size() > length
		? output.substr(output.size() - length) : output;
	return text;
}


//! Copies \a output to the serial log, for a failed check.
static void
log_output(const char* label, const std::string& output)
{
	size_t start = 0;
	int lines = 0;
	while (start < output.size() && lines < 60) {
		size_t end = output.find('\n', start);
		if (end == std::string::npos)
			end = output.size();
		printf("CE-INFO %s: %s\n", label,
			output.substr(start, end - start).c_str());
		start = end + 1;
		lines++;
	}
	fflush(stdout);
}


static bool
active(const char* file, const char* directory = kSystemPackages)
{
	return access((std::string(directory) + "/" + file).c_str(), F_OK) == 0;
}


/*!	Builds the package \a name-\a version in \a directory: \a provides holds
	extra provides lines, \a extra whole lines (requires, flags, replaces,
	conflicts).
*/
static bool
make_package(const std::string& directory, const char* name,
	const char* version, const char* vendor, const char* packager,
	const char* provides, const char* extra, std::string& error,
	std::string* _path = NULL)
{
	std::string content = std::string(kWorkDir) + "/content-" + name + "-"
		+ version;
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
		"description\t\t\"Only used by the pkg_boundary test.\"\n"
		"packager\t\t\"%s\"\n"
		"vendor\t\t\t\"%s\"\n"
		"copyrights\t\t\"2026 Renga contributors\"\n"
		"licenses\t\t\"MIT\"\n"
		"provides {\n\t%s = %s\n%s\n}\n"
		"%s\n",
		name, version, packager, vendor, name, providedVersion.c_str(),
		provides, extra);
	if (!write_file(content + "/.PackageInfo", text)) {
		error = "cannot write .PackageInfo";
		return false;
	}

	std::string path = directory + "/" + name + "-" + version + "-any.hpkg";
	if (_path != NULL)
		*_path = path;
	if (run("package create -q -C " + content + " " + path, output) != 0) {
		error = std::string("package create ") + name + ": " + output;
		return false;
	}
	return true;
}


/*!	Creates the repository \a name from the package files \a files (in its
	directory; package_repo wants them all of the repository's \a vendor),
	its cache and its configuration with \a identifier and \a priority.
*/
static bool
make_repository(const char* name, const char* vendor,
	const char* identifier, int priority,
	const std::vector<std::string>& files, std::string& error)
{
	std::string dir = std::string(kWorkDir) + "/" + name;
	char text[1024];
	snprintf(text, sizeof(text),
		"name %s\n"
		"vendor \"%s\"\n"
		"summary \"pkg_boundary test repository\"\n"
		"priority 1\n"
		"baseurl file://%s\n"
		"identifier %s\n"
		"architecture x86_64\n",
		name, vendor, dir.c_str(), identifier);
	if (!write_file(dir + "/repo.info", text)) {
		error = "cannot write repo.info";
		return false;
	}
	std::string list;
	for (size_t i = 0; i < files.size(); i++)
		list += " " + files[i];
	std::string output;
	if (run("cd " + dir + " && package_repo create -q repo.info" + list,
			output) != 0) {
		error = std::string("package_repo create ") + name + ": " + output;
		return false;
	}
	// what a refresh compares first (pkgman install without -R)
	if (run("cd " + dir + " && sha256sum repo | cut -d' ' -f1 > repo.sha256",
			output) != 0) {
		error = "repo.sha256: " + output;
		return false;
	}
	if (run(std::string("mkdir -p ") + kCacheDir + " && cp " + dir + "/repo "
			+ kCacheDir + "/" + name, output) != 0) {
		error = "cache: " + output;
		return false;
	}

	snprintf(text, sizeof(text),
		"cfgversion=2\n"
		"baseurl=file://%s\n"
		"identifier=%s\n"
		"url=%s\n"
		"priority=%d\n",
		dir.c_str(), identifier, identifier, priority);
	if (!write_file(std::string(kConfigDir) + "/" + name, text)) {
		error = "cannot write config";
		return false;
	}
	return true;
}


//! Moves the other repositories' configurations aside (full-sync).
static void
save_other_configs()
{
	std::string output;
	run(std::string("mkdir -p ") + kSavedConfigs + " && cd " + kConfigDir
		+ " && for f in *; do case $f in CETest*) ;; *) mv \"$f\" "
		+ kSavedConfigs + "/ ;; esac; done", output);
}


static void
restore_other_configs()
{
	std::string output;
	run(std::string("if [ -d ") + kSavedConfigs + " ]; then mv "
		+ kSavedConfigs + "/* " + kConfigDir + "/ 2>/dev/null; rmdir "
		+ kSavedConfigs + "; fi", output);
}


static void
clean_up()
{
	std::string output;
	restore_other_configs();
	for (size_t i = 0; i < sizeof(kPackages) / sizeof(kPackages[0]); i++) {
		std::string name = kPackages[i];
		run("if ls " + std::string(kSystemPackages) + "/" + name
			+ "-*-any.hpkg >/dev/null 2>&1; then pkgman uninstall -y "
			+ name + "; fi", output);
		run("if ls " + std::string(kHomePackages) + "/" + name
			+ "-*-any.hpkg >/dev/null 2>&1; then pkgman uninstall -H -y "
			+ name + "; fi", output);
	}
	unlink(kFaultFile);
	unlink(kSettingsFile);
	run(std::string("rm -rf ") + kWorkDir + " " + kConfigDir
		+ "/CETestPorts " + kConfigDir + "/CETestRengaRepo " + kCacheDir
		+ "/CETestPorts " + kCacheDir + "/CETestRengaRepo", output);
}


static const char* kPorter = "A porter <porter@renga.invalid>";
static const char* kRengaPackager = "Renga harness <harness@renga.invalid>";
static const char* kMarker = "\trenga_package = 1";


static bool
setup(std::string& error)
{
	// pkgman downloads <baseurl>/packages/<file>
	std::string ports = std::string(kWorkDir) + "/CETestPorts/packages";
	std::string renga = std::string(kWorkDir) + "/CETestRengaRepo/packages";
	std::string files = kFilesDir;
	std::vector<std::string> portsFiles, rengaFiles;
	std::string path;

	bool made
		// installed from files
		= make_package(files, "cetestrenga", "1-100", "Techniix",
			kRengaPackager, "\trenga_package = 1\n\tlib:libcetestrenga = 1", "",
			error)
		&& make_package(files, "cetestfree", "1-1", "Haiku Project", kPorter,
			"", "", error)
		&& make_package(files, "cetestnb", "1-1", "Haiku Project", kPorter,
			"\tlib:libcetestrenga = 1", "", error)
		&& make_package(files, "cetestrenga", "2-1", "Haiku Project",
			kPorter, "\tlib:libcetestrenga = 2", "", error)
		&& make_package(files, "cetestshadow", "1-1", "Haiku Project",
			kPorter, "\tlib:libcetestrenga = 1", "", error)
		&& make_package(files, "cetestsys", "1-100", "Techniix",
			kRengaPackager, "\trenga_package = 1\n\tcmd:cetestcmd",
			"flags system_package", error)
		&& make_package(files, "cetestcmdpkg", "1-1", "Haiku Project",
			kPorter, "\tcmd:cetestcmd", "", error)
		&& make_package(files, "cetestrv", "1-1", "Haiku Project", kPorter,
			"", "", error)
		&& make_package(files, "cetestplain", "1-1", "Haiku Project",
			kPorter, "", "", error)
		// CETestPorts
		&& make_package(ports, "cetestrenga", "2-1", "Haiku Project",
			kPorter, "\tlib:libcetestrenga = 2", "", error, &path)
		&& (portsFiles.push_back(path), true)
		&& make_package(ports, "cetestfree", "2-1", "Haiku Project", kPorter,
			"", "", error, &path)
		&& (portsFiles.push_back(path), true)
		&& make_package(ports, "cetestneeds", "1-1", "Haiku Project", kPorter,
			"", "requires {\n\tcetestrenga >= 2\n}", error, &path)
		&& (portsFiles.push_back(path), true)
		&& make_package(ports, "cetestnb", "2-1", "Haiku Project", kPorter,
			"\tlib:libcetestrenga = 1", "", error, &path)
		&& (portsFiles.push_back(path), true)
		&& make_package(ports, "cetestplain", "2-1", "Haiku Project",
			kPorter, "", "", error, &path)
		&& (portsFiles.push_back(path), true)
		// a higher version under the name of a system package of the image
		// (on its list, data/package-boundary/system-packages)
		&& make_package(ports, "haiku_datatranslators", "r99-1",
			"Haiku Project", kPorter, "", "", error, &path)
		&& (portsFiles.push_back(path), true)
		// CETestRengaRepo (configured later)
		&& make_package(renga, "cetestrenga", "1-101", "Techniix",
			kRengaPackager, "\trenga_package = 1\n\tlib:libcetestrenga = 1", "",
			error, &path)
		&& (rengaFiles.push_back(path), true)
		&& make_package(renga, "cetestrv", "1-100", "Techniix",
			kRengaPackager, kMarker, "", error, &path)
		&& (rengaFiles.push_back(path), true)
		&& make_repository("CETestPorts", "Haiku Project", kPortsIdentifier,
			2, portsFiles, error);
	return made;
}


static bool
add_renga_repository(std::string& error)
{
	std::string renga = std::string(kWorkDir) + "/CETestRengaRepo/packages";
	std::vector<std::string> files;
	files.push_back(renga + "/cetestrenga-1-101-any.hpkg");
	files.push_back(renga + "/cetestrv-1-100-any.hpkg");
	return make_repository("CETestRengaRepo", "Techniix", kRengaIdentifier, 1,
		files, error);
}


static std::string
file(const char* name)
{
	return std::string(kFilesDir) + "/" + name;
}


//! The old state directories (state_*) of \a packages, sorted.
static std::vector<std::string>
states(const char* packages)
{
	std::vector<std::string> names;
	DIR* dir = opendir((std::string(packages) + "/administrative").c_str());
	if (dir == NULL)
		return names;
	while (dirent* entry = readdir(dir)) {
		if (strncmp(entry->d_name, "state_", 6) == 0)
			names.push_back(entry->d_name);
	}
	closedir(dir);
	std::sort(names.begin(), names.end());
	return names;
}


//! The state directories in \a after that are not in \a before.
static std::vector<std::string>
new_states(const std::vector<std::string>& before,
	const std::vector<std::string>& after)
{
	std::vector<std::string> created;
	for (size_t i = 0; i < after.size(); i++) {
		if (std::find(before.begin(), before.end(), after[i]) == before.end())
			created.push_back(after[i]);
	}
	return created;
}


/*!	The restore point package_daemon made for a transaction that replaced
	the Renga package \a rengaFile with \a foreignFile in \a packages: the
	single new state of \a created, its note with the reason line, the
	pair in renga-replaced, the replaced file in it and its label. Returns
	a description of what is missing ("" if nothing), the state in \a
	_state and its label in \a _label.
*/
static std::string
check_restore_point(const char* packages,
	const std::vector<std::string>& created, const std::string& rengaFile,
	const std::string& foreignFile, std::string& _state, std::string& _label)
{
	_state.clear();
	_label.clear();
	if (created.size() != 1) {
		char text[64];
		snprintf(text, sizeof(text), "%d new states, want 1",
			(int)created.size());
		return text;
	}
	_state = created[0];
	std::string directory = std::string(packages) + "/administrative/"
		+ _state + "/";
	std::string note = read_file(directory + BootState::kRestorePointFile);
	std::string pairs = read_file(directory + "renga-replaced");
	char label[160] = "";
	BootState::format_state_label(_state.c_str(), note.c_str(), label,
		sizeof(label));
	_label = label;

	std::string missing;
	if (!contains(note, "replaced ") || !contains(note, "changes "))
		missing += "note without replaced/changes; ";
	if (!contains(note, "\nreason renga-replacement 1\n"))
		missing += "no \"reason renga-replacement 1\" line; ";
	if (pairs != rengaFile + " -> " + foreignFile + "\n")
		missing += "renga-replaced is \"" + pairs + "\"; ";
	if (access((directory + rengaFile).c_str(), F_OK) != 0)
		missing += rengaFile + " not in the state; ";
	if (_label.compare(0, 33, "Before replacing Renga packages, ") != 0)
		missing += "label \"" + _label + "\"; ";
	if (!missing.empty())
		missing += "note \"" + note + "\"";
	return missing;
}


struct YesDecisionProvider : BPackageKit::BDecisionProvider {
	virtual bool YesNoDecisionNeeded(const BString& description,
		const BString& question, const BString& yes, const BString& no,
		const BString& defaultChoice)
	{
		return true;
	}
};


/*!	The clean-up pkgman and SoftwareUpdater run (CleanUpAdminDirectory-
	Request), for home, keeping \a keep states and not by age.
*/
static status_t
clean_up_home_states(int32 keep)
{
	BPackageKit::BInstallationLocationInfo info;
	status_t error = BPackageKit::BPackageRoster().GetInstallationLocationInfo(
		BPackageKit::B_PACKAGE_INSTALLATION_LOCATION_HOME, info);
	if (error != B_OK)
		return error;
	YesDecisionProvider decisionProvider;
	BSupportKit::BJobStateListener listener;
	BPackageKit::BContext context(decisionProvider, listener);
	BPackageKit::CleanUpAdminDirectoryRequest request(context, info,
		time(NULL) + 3600, keep);
	return request.Process();
}


//! The Renga test package is still 1-100, and nothing else of its name.
static bool
renga_kept()
{
	return active("cetestrenga-1-100-any.hpkg")
		&& !active("cetestrenga-2-1-any.hpkg")
		&& !active("cetestrenga-1-101-any.hpkg");
}


/*!	M-4 PR 4: the restore point of a replacement when its early note
	cannot be written, with the switch off, and in home; the clean-up
	keeps it. Starts with the foreign cetestrenga-2-1 active in system
	(override.replaces).
*/
static void
test_restore_point()
{
	std::string output, state, label;
	std::string renga100 = "cetestrenga-1-100-any.hpkg";
	std::string foreign21 = "cetestrenga-2-1-any.hpkg";

	// back to the Renga package (foreign -> Renga, allowed)
	int status = run("pkgman install -y -R " + file(renga100.c_str()),
		output);
	bool back = status == 0 && renga_kept();

	// override.restore_point.note_failure: package_daemon fails writing
	// the early note (fault injection), so the replacement is refused
	// before anything moves
	std::vector<std::string> before = states(kSystemPackages);
	bool fault = write_file(kFaultFile, "pkg_boundary\n");
	status = run("pkgman install -y -R --allow-non-renga=cetestrenga "
		+ file(foreign21.c_str()), output);
	std::vector<std::string> created = new_states(before,
		states(kSystemPackages));
	unlink(kFaultFile);
	bool kept = renga_kept();
	report("override.restore_point.note_failure", back && fault
			&& status != 0 && kept && created.empty()
			&& contains(output, "renga-test-fail-restore-point-note"),
		"back to 1-100 %s; fault file %s; override install: exit %d, %s, %d "
		"new states; \"%s\"", back ? "ok" : "failed",
		fault ? "written" : "not written", status,
		renga_kept() ? "1-100 kept" : "replaced", (int)created.size(),
		line_with(output, "failed to commit").c_str());
	if (!renga_kept())
		run("pkgman install -y -R " + file(renga100.c_str()), output);

	// override.restore_point.switch_off: "guard off" accepts the
	// replacement without an override, and still labels the old state
	before = states(kSystemPackages);
	bool off = write_file(kSettingsFile, "guard off\n");
	status = run("pkgman install -y -R " + file(foreign21.c_str()), output);
	unlink(kSettingsFile);
	bool replaced = active(foreign21.c_str()) && !active(renga100.c_str());
	std::string missing = check_restore_point(kSystemPackages,
		new_states(before, states(kSystemPackages)), renga100, foreign21,
		state, label);
	report("override.restore_point.switch_off", off && status == 0
			&& replaced && missing.empty(),
		"guard off, pkgman install -y <2-1.hpkg>: exit %d, %s; state %s, "
		"label \"%s\"%s%s", status, replaced ? "2-1 active" : "not replaced",
		state.c_str(), label.c_str(), missing.empty() ? "" : ": ",
		missing.c_str());

	// override.restore_point.home: the same replacement in home; pkgman
	// gives the old state's path, not "restore point" (the boot menu
	// starts only system states)
	int installed = run("pkgman install -H -y -R " + file(renga100.c_str()),
		output);
	before = states(kHomePackages);
	status = run("pkgman install -H -y -R --allow-non-renga=cetestrenga "
		+ file(foreign21.c_str()), output);
	created = new_states(before, states(kHomePackages));
	replaced = active(foreign21.c_str(), kHomePackages)
		&& !active(renga100.c_str(), kHomePackages);
	missing = check_restore_point(kHomePackages, created, renga100,
		foreign21, state, label);
	std::string pathLine = "The replaced Renga packages are kept in \""
		+ std::string(kHomePackages) + "/administrative/" + state + "\"";
	if (!contains(output, pathLine.c_str()))
		missing += "; no line \"" + pathLine + "\"";
	if (contains(output, "Restore point"))
		missing += "; pkgman said \"" + line_with(output, "Restore point")
			+ "\"";
	report("override.restore_point.home", installed == 0 && status == 0
			&& replaced && missing.empty(),
		"1-100 into home: exit %d; override install -H: exit %d, %s; \"%s\"%s"
		"%s", installed, status, replaced ? "2-1 active" : "not replaced",
		line_with(output, "Renga packages are kept").c_str(),
		missing.empty() ? "" : ": ", missing.c_str());
	std::string labelled = created.size() == 1 ? created[0] : "";

	// a second labelled home state, then three more home transactions
	run("pkgman uninstall -H -y cetestrenga", output);
	run("pkgman install -H -y -R " + file(renga100.c_str()), output);
	before = states(kHomePackages);
	run("pkgman install -H -y -R --allow-non-renga=cetestrenga "
		+ file(foreign21.c_str()), output);
	created = new_states(before, states(kHomePackages));
	std::string labelled2 = created.size() == 1 ? created[0] : "";
	run("pkgman uninstall -H -y cetestrenga", output);
	run("pkgman install -H -y -R " + file("cetestfree-1-1-any.hpkg"), output);
	run("pkgman uninstall -H -y cetestfree", output);

	// The first labelled state loses its note (as if a rewrite had been
	// cut short); its renga-replaced file still marks it.
	bool emptied = !labelled.empty() && write_file(std::string(kHomePackages)
		+ "/administrative/" + labelled + "/restore-point", "");

	// cleanup.keeps_restore_point and .note_lost: a clean-up that keeps
	// one state
	std::vector<std::string> beforeCleanUp = states(kHomePackages);
	status_t error = clean_up_home_states(1);
	std::vector<std::string> after = states(kHomePackages);
	bool labelKept = !labelled2.empty() && std::find(after.begin(),
		after.end(), labelled2) != after.end();
	bool lostKept = !labelled.empty() && std::find(after.begin(),
		after.end(), labelled) != after.end();
	report("cleanup.keeps_restore_point", error == B_OK && labelKept
			&& after.size() < beforeCleanUp.size(),
		"labelled home state %s; clean-up (keep 1): %s; %d states before, %d "
		"after, the labelled one %s", labelled2.empty() ? "none"
			: labelled2.c_str(), strerror(error), (int)beforeCleanUp.size(),
		(int)after.size(), labelKept ? "kept" : "removed");
	report("cleanup.keeps_restore_point.note_lost", error == B_OK && emptied
			&& lostKept && after.size() == 3,
		"home state %s with renga-replaced and an empty note: %s; %d states "
		"after (want the two labelled ones and the newest)",
		labelled.empty() ? "none" : labelled.c_str(),
		lostKept ? "kept" : "removed", (int)after.size());

	// cleanup.keep_n_restore_points (M-4 PR 5): with "keep_restore_points
	// 1" in the switch's settings file (as Control Panel writes it) the
	// clean-up keeps only the newest labelled state
	bool written = write_file(kSettingsFile, "guard on\nkeep_restore_points "
		"1\n");
	error = clean_up_home_states(1);
	std::vector<std::string> afterKeep = states(kHomePackages);
	unlink(kSettingsFile);
	bool newestKept = !labelled2.empty() && std::find(afterKeep.begin(),
		afterKeep.end(), labelled2) != afterKeep.end();
	bool oldestGone = !labelled.empty() && std::find(afterKeep.begin(),
		afterKeep.end(), labelled) == afterKeep.end();
	report("cleanup.keep_n_restore_points", written && error == B_OK
			&& newestKept && oldestGone && afterKeep.size() == 2,
		"keep_restore_points 1: clean-up %s; newest labelled %s %s, oldest "
		"%s %s; %d states after (want 2)", strerror(error),
		labelled2.c_str(), newestKept ? "kept" : "removed", labelled.c_str(),
		oldestGone ? "removed" : "kept", (int)afterKeep.size());
}


/*!	softwareupdater.renga_kept (M-4 PR 6): SoftwareUpdater's update, with
	only the file:// test repositories configured (so it needs no network),
	lists the hidden cetestrenga-2-1 under "Renga packages kept" ("-v"
	prints the list it shows before asking). The update is never
	confirmed: SoftwareUpdater is killed once it asks, or after two minutes.
*/
static void
test_software_updater()
{
	const char* app = "/boot/system/apps/SoftwareUpdater";
	if (access(app, X_OK) != 0) {
		printf("CE-INFO no SoftwareUpdater on this image\n");
		fflush(stdout);
		return;
	}
	std::string out = std::string(kWorkDir) + "/softwareupdater.out";
	std::string output;
	run(std::string(app) + " -v update > " + out + " 2>&1 & echo $! > "
		+ kWorkDir + "/softwareupdater.pid", output, NULL, 10);
	std::string pid = read_file(std::string(kWorkDir)
		+ "/softwareupdater.pid");
	std::string text;
	for (int i = 0; i < 120; i++) {
		sleep(1);
		text = read_file(out);
		if (contains(text, "Renga package kept: cetestrenga"))
			break;
		if (i == 30) {
			printf("CE-HOST screenshot pkg_boundary_softwareupdater\n");
			fflush(stdout);
		}
		if (i % 15 == 14) {
			printf("CE-INFO waiting for SoftwareUpdater's list\n");
			fflush(stdout);
		}
	}
	if (!pid.empty())
		run("kill -9 " + pid, output);
	run("sleep 1", output);
	bool kept = renga_kept() && active("cetestfree-1-1-any.hpkg");
	std::string line = line_with(text, "Renga package kept: cetestrenga");
	if (line.empty())
		log_output("softwareupdater", text);
	report("softwareupdater.renga_kept", !line.empty()
			&& contains(line, "1-100") && contains(line, "2-1") && kept,
		"\"%s\"; %s%s", line.c_str(), kept ? "nothing changed"
			: "packages changed", line.empty()
			? ("; " + excerpt(text, 240)).c_str() : "");
}


static void
test_boundary()
{
	// Only the test repositories while the test runs: no command waits for
	// a network the run may not have, and nothing else can be planned.
	save_other_configs();

	std::string error;
	bool made = setup(error);
	report("setup", made, "%s", made ? "test packages and CETestPorts "
		"(HaikuPorts identifier) created" : error.c_str());
	if (!made)
		return;

	std::string output;
	int status = run("pkgman install -y -R " + file("cetestnb-1-1-any.hpkg")
		+ " " + file("cetestfree-1-1-any.hpkg") + " "
		+ file("cetestplain-1-1-any.hpkg"), output);
	int status2 = run("pkgman install -y -R "
		+ file("cetestrenga-1-100-any.hpkg"), output);
	bool installed = active("cetestrenga-1-100-any.hpkg")
		&& active("cetestnb-1-1-any.hpkg") && active("cetestfree-1-1-any.hpkg");
	report("fixture.installed", installed, "cetestnb-1-1 and cetestfree-1-1 "
		"(foreign), then cetestrenga-1-100 (Renga) from files: exit %d, %d %s",
		status, status2, installed ? "" : excerpt(output).c_str());
	if (!installed)
		return;

	test_software_updater();

	// update.renga_kept (M-4 check 1)
	status = run("pkgman update -y -R cetestrenga", output);
	std::string hidden = line_with(output, "offers cetestrenga-2-1");
	report("update.renga_kept", renga_kept() && contains(hidden, "(Renga)")
			&& contains(hidden, "(HaikuPorts)"),
		"pkgman update -y -R cetestrenga: exit %d, %s; hidden: \"%s\"",
		status, renga_kept() ? "cetestrenga-1-100 kept" : "cetestrenga replaced",
		hidden.empty() ? excerpt(output).c_str() : hidden.c_str());
	if (!renga_kept())
		run("pkgman install -y -R " + file("cetestrenga-1-100-any.hpkg"),
			output);

	// update.others_still_updated
	status = run("pkgman update -y -R cetestrenga cetestfree", output);
	bool freeUpdated = active("cetestfree-2-1-any.hpkg");
	report("update.others_still_updated", renga_kept() && freeUpdated,
		"pkgman update -y -R cetestrenga cetestfree: exit %d, cetestfree %s, "
		"cetestrenga %s", status, freeUpdated ? "2-1" : "not updated",
		renga_kept() ? "kept at 1-100" : "replaced");
	if (!renga_kept())
		run("pkgman install -y -R " + file("cetestrenga-1-100-any.hpkg"),
			output);

	// shadow.existing_update.allowed: cetestnb already coexisted with the
	// Renga package and shares lib:libcetestrenga
	status = run("pkgman update -y -R cetestnb", output);
	bool nbUpdated = active("cetestnb-2-1-any.hpkg");
	report("shadow.existing_update.allowed", status == 0 && nbUpdated,
		"pkgman update -y -R cetestnb (a neighbour sharing "
		"lib:libcetestrenga): exit %d, %s %s", status,
		nbUpdated ? "updated to 2-1" : "not updated",
		nbUpdated ? "" : excerpt(output).c_str());

	// update.system_package_kept: a higher version from another source
	// under the name of a system package the image lists, answered "no"
	std::string translatorsBefore, translatorsAfter;
	run(std::string("ls ") + kSystemPackages
		+ " | grep '^haiku_datatranslators-'", translatorsBefore);
	status = run("pkgman update -R haiku_datatranslators", output,
		"no\nno\n");
	run(std::string("ls ") + kSystemPackages
		+ " | grep '^haiku_datatranslators-'", translatorsAfter);
	hidden = line_with(output, "offers haiku_datatranslators-r99-1");
	bool systemKept = !translatorsBefore.empty()
		&& translatorsBefore == translatorsAfter
		&& line_with(output, "package haiku_datatranslators").empty();
	report("update.system_package_kept", systemKept && !hidden.empty(),
		"pkgman update -R haiku_datatranslators (CETestPorts offers r99-1, "
		"answered no): exit %d, %s, planned: %s; hidden: \"%s\"", status,
		translatorsBefore == translatorsAfter ? "unchanged" : "changed",
		line_with(output, "package haiku_datatranslators").empty() ? "no"
			: "yes",
		hidden.empty() ? excerpt(output).c_str() : hidden.c_str());

	// update.everything: a plain update with only the test repositories;
	// skipped when the system package was not kept, so a broken guard does
	// not replace it with a test package
	if (systemKept) {
		status = run("pkgman update -y -R", output);
		bool plainUpdated = active("cetestplain-2-1-any.hpkg");
		report("update.everything", status == 0 && renga_kept()
				&& plainUpdated,
			"pkgman update -y -R: exit %d, cetestrenga %s, cetestplain %s %s",
			status, renga_kept() ? "kept at 1-100" : "replaced",
			plainUpdated ? "2-1" : "not updated",
			status == 0 ? "" : excerpt(output, 200).c_str());
		if (!renga_kept())
			run("pkgman install -y -R " + file("cetestrenga-1-100-any.hpkg"),
				output);
	} else {
		report("update.everything", false, "skipped: "
			"update.system_package_kept failed");
	}

	// override.bare_needs_names: a bare --allow-non-renga on an update of
	// everything would open the whole system
	status = run("pkgman update -y -R --allow-non-renga", output);
	report("override.bare_needs_names", status == 1 && renga_kept()
			&& contains(output, "--allow-non-renga=<name>"),
		"pkgman update -y -R --allow-non-renga: exit %d, %s; \"%s\"", status,
		renga_kept() ? "cetestrenga kept" : "cetestrenga replaced",
		line_with(output, "--allow-non-renga").c_str());

	// full_sync.renga_kept: answered "no"
	status = run("pkgman full-sync -R", output, "no\nno\n");
	std::string planned = line_with(output, "package cetestrenga-");
	hidden = line_with(output, "offers cetestrenga-2-1");
	report("full_sync.renga_kept", planned.empty() && !hidden.empty()
			&& renga_kept(),
		"pkgman full-sync -R (CETestPorts only, answered no): exit %d; "
		"cetestrenga in the plan: %s; hidden: \"%s\"", status,
		planned.empty() ? "no" : planned.c_str(),
		hidden.empty() ? excerpt(output).c_str() : hidden.c_str());

	// install.foreign_file_refused
	status = run("pkgman install -y -R " + file("cetestrenga-2-1-any.hpkg"),
		output);
	std::string refusal = line_with(output, "cetestrenga-1-100 (Renga) -> ");
	report("install.foreign_file_refused", status != 0 && renga_kept()
			&& contains(refusal, "cetestrenga-2-1 from local file")
			&& contains(refusal, "(other (local file))"),
		"pkgman install -y <cetestrenga-2-1.hpkg>: exit %d, %s; \"%s\"",
		status, renga_kept() ? "kept" : "replaced",
		refusal.empty() ? excerpt(output).c_str() : refusal.c_str());
	if (!renga_kept())
		run("pkgman install -y -R " + file("cetestrenga-1-100-any.hpkg"),
			output);

	// install.unsolvable_names_hidden
	status = run("pkgman install -y -R cetestneeds", output);
	hidden = line_with(output, "offers cetestrenga-2-1");
	report("install.unsolvable_names_hidden", status != 0 && renga_kept()
			&& contains(output, "problem") && !hidden.empty()
			&& !active("cetestneeds-1-1-any.hpkg"),
		"pkgman install -y -R cetestneeds (needs cetestrenga >= 2): exit %d, "
		"%s, problem %s; hidden: \"%s\"", status,
		renga_kept() ? "kept" : "replaced",
		contains(output, "problem") ? "reported" : "missing",
		hidden.empty() ? excerpt(output).c_str() : hidden.c_str());
	if (!renga_kept()) {
		run("pkgman uninstall -y cetestneeds", output);
		run("pkgman install -y -R " + file("cetestrenga-1-100-any.hpkg"),
			output);
	}

	// haikuporter.get_dependencies (M-4 check 3): exactly HaikuPorter's
	// call (DependencyResolver.py: pkgman install -y <requires>)
	status = run("pkgman install -y 'cetestrenga>=2'", output);
	hidden = line_with(output, "offers cetestrenga-2-1");
	if (hidden.empty())
		log_output("haikuporter output", output);
	report("haikuporter.get_dependencies", status != 0 && renga_kept()
			&& !hidden.empty(),
		"pkgman install -y 'cetestrenga>=2': exit %d, %s; hidden: \"%s\"",
		status, renga_kept() ? "1-100 still active" : "replaced",
		hidden.empty() ? excerpt(output).c_str() : hidden.c_str());
	if (!renga_kept())
		run("pkgman install -y -R " + file("cetestrenga-1-100-any.hpkg"),
			output);

	// shadow.home: the same name in home is found first
	status = run("pkgman install -H -y -R "
		+ file("cetestrenga-2-1-any.hpkg"), output);
	bool inHome = active("cetestrenga-2-1-any.hpkg", kHomePackages);
	report("shadow.home", status != 0 && !inHome,
		"pkgman install -H -y <cetestrenga-2-1.hpkg>: exit %d, %s; \"%s\"",
		status, inHome ? "installed in home" : "nothing in home",
		line_with(output, "shadow").c_str());
	if (inHome)
		run("pkgman uninstall -H -y cetestrenga", output);

	// shadow.provides: another name, the same lib:
	status = run("pkgman install -y -R " + file("cetestshadow-1-1-any.hpkg"),
		output);
	bool shadowActive = active("cetestshadow-1-1-any.hpkg");
	report("shadow.provides", status != 0 && !shadowActive,
		"pkgman install -y <cetestshadow-1-1.hpkg> (lib:libcetestrenga): "
		"exit %d, %s; \"%s\"", status,
		shadowActive ? "installed" : "not installed",
		line_with(output, "shadow").c_str());
	if (shadowActive)
		run("pkgman uninstall -y cetestshadow", output);

	// override.foreign_name_does_not_unlock: naming the foreign package
	// does not unlock the Renga package it shadows (architect decision)
	status = run("pkgman install -y -R --allow-non-renga=cetestshadow "
		+ file("cetestshadow-1-1-any.hpkg"), output);
	shadowActive = active("cetestshadow-1-1-any.hpkg");
	report("override.foreign_name_does_not_unlock", status != 0
			&& !shadowActive,
		"pkgman install -y --allow-non-renga=cetestshadow "
		"<cetestshadow-1-1.hpkg>: exit %d, %s; \"%s\"", status,
		shadowActive ? "installed" : "not installed",
		line_with(output, "shadow").c_str());
	if (shadowActive)
		run("pkgman uninstall -y cetestshadow", output);

	// shadow.system_package.allowed: packagefs gives the file to a
	// system_package in the same location
	int sysStatus = run("pkgman install -y -R "
		+ file("cetestsys-1-100-any.hpkg"), output);
	status = run("pkgman install -y -R " + file("cetestcmdpkg-1-1-any.hpkg"),
		output);
	bool cmdActive = active("cetestcmdpkg-1-1-any.hpkg");
	report("shadow.system_package.allowed", sysStatus == 0 && status == 0
			&& cmdActive,
		"cetestsys-1-100 (Renga, system_package, cmd:cetestcmd) exit %d; "
		"cetestcmdpkg-1-1 (foreign, the same cmd:) exit %d, %s %s",
		sysStatus, status, cmdActive ? "installed" : "not installed",
		cmdActive ? "" : excerpt(output).c_str());
	run("pkgman uninstall -y cetestcmdpkg", output);
	run("pkgman uninstall -y cetestsys", output);

	// override.names_only: names another package, so cetestrenga stays
	status = run("pkgman update -y -R --allow-non-renga=cetestfree "
		"cetestrenga cetestfree", output);
	report("override.names_only", status == 0 && renga_kept(),
		"pkgman update -y -R --allow-non-renga=cetestfree cetestrenga "
		"cetestfree: exit %d, %s %s", status,
		renga_kept() ? "cetestrenga kept" : "cetestrenga replaced",
		status == 0 ? "" : excerpt(output, 160).c_str());
	if (!renga_kept())
		run("pkgman install -y -R " + file("cetestrenga-1-100-any.hpkg"),
			output);

	// origin.labels: the plan with the override, answered "no"
	status = run("pkgman update -R --allow-non-renga=cetestrenga cetestrenga",
		output, "no\nno\n");
	std::string plan = line_with(output, "upgrade package cetestrenga-");
	report("origin.labels", contains(plan, "[Renga -> HaikuPorts]")
			&& contains(plan, "! replaces a Renga package") && renga_kept(),
		"plan line \"%s\" (exit %d, answered no)",
		plan.empty() ? excerpt(output, 200).c_str() : plan.c_str(), status);

	// switch.off (M-4 PR 5, section 5): the switch as Repositories and
	// Renga Depot write it (RengaBoundary::WriteSettings()); with it off,
	// update.renga_kept's plan takes 2-1 and warns
	status_t written = BPackageKit::BPrivate::RengaBoundary::WriteSettings(
		false, 3);
	std::string settings = read_file(kSettingsFile);
	bool readOff = !BPackageKit::BPrivate::RengaBoundary::IsGuardEnabled();
	status = run("pkgman update -y -R cetestrenga", output);
	bool took = active("cetestrenga-2-1-any.hpkg");
	std::string warning = line_with(output, "! replaces a Renga package");
	status_t rewritten = BPackageKit::BPrivate::RengaBoundary::WriteSettings(
		true, 3);
	bool readOn = BPackageKit::BPrivate::RengaBoundary::IsGuardEnabled();
	unlink(kSettingsFile);
	report("switch.off", written == B_OK && readOff && status == 0 && took
			&& !warning.empty() && contains(settings, "guard off")
			&& contains(settings, "keep_restore_points 3")
			&& rewritten == B_OK && readOn,
		"written %s (\"%s\"), read back %s; pkgman update -y -R "
		"cetestrenga: exit %d, %s; \"%s\"; on again: %s",
		strerror(written), settings.c_str(), readOff ? "off" : "on", status,
		took ? "2-1 taken" : "kept", warning.c_str(), readOn ? "on" : "off");
	if (took) {
		run("pkgman install -y -R " + file("cetestrenga-1-100-any.hpkg"),
			output);
	}

	// renga_to_renga.allowed
	made = add_renga_repository(error);
	status = run("pkgman update -y -R cetestrenga", output);
	bool to101 = active("cetestrenga-1-101-any.hpkg");
	report("renga_to_renga.allowed", made && status == 0 && to101,
		"CETestRengaRepo %s; pkgman update -y -R cetestrenga: exit %d, %s",
		made ? "configured" : error.c_str(), status,
		to101 ? "1-100 -> 1-101" : excerpt(output, 200).c_str());

	// override.replaces (M-4 check 2)
	std::string rengaFile = to101 ? "cetestrenga-1-101-any.hpkg"
		: "cetestrenga-1-100-any.hpkg";
	std::vector<std::string> statesBefore = states(kSystemPackages);
	status = run("pkgman install -y -R --allow-non-renga=cetestrenga "
		+ file("cetestrenga-2-1-any.hpkg"), output);
	std::string pair = "confirmed replacement: " + rengaFile
		+ " -> cetestrenga-2-1-any.hpkg";
	bool replaced = active("cetestrenga-2-1-any.hpkg")
		&& !active(rengaFile.c_str());
	report("override.replaces", status == 0 && replaced
			&& count_of(output, "confirmed replacement: ") == 1
			&& contains(output, pair.c_str()),
		"pkgman install -y --allow-non-renga=cetestrenga <2-1.hpkg>: exit %d, "
		"%s; \"%s\"", status, replaced ? "2-1 active" : "not replaced",
		line_with(output, "confirmed replacement").c_str());

	// override.restore_point (M-4 PR 4): the old state is labelled
	std::string state, label;
	std::string missing = check_restore_point(kSystemPackages,
		new_states(statesBefore, states(kSystemPackages)), rengaFile,
		"cetestrenga-2-1-any.hpkg", state, label);
	std::string printed = line_with(output, "Restore point: ");
	if (!contains(printed, ("Restore point: " + label).c_str())
		|| !contains(output, "\"Boot and recovery\" in Control Panel"))
		missing += "; pkgman printed \"" + printed + "\"";
	report("override.restore_point", replaced && missing.empty(),
		"state %s, label \"%s\"%s%s", state.c_str(), label.c_str(),
		missing.empty() ? "" : ": ", missing.c_str());

	// foreign_to_renga.allowed: a HaikuPorts build replaced by Renga's
	run("pkgman install -y -R " + file("cetestrv-1-1-any.hpkg"), output);
	status = run("pkgman update -y -R cetestrv", output);
	bool rv = active("cetestrv-1-100-any.hpkg");
	report("foreign_to_renga.allowed", status == 0 && rv,
		"cetestrv-1-1 (HaikuPorts) -> 1-100 (Renga): exit %d, %s", status,
		rv ? "updated" : excerpt(output, 200).c_str());

	// uninstall.allowed: removing a Renga package activates nothing
	status = run("pkgman uninstall -y cetestrv", output);
	rv = active("cetestrv-1-100-any.hpkg");
	report("uninstall.allowed", status == 0 && !rv,
		"pkgman uninstall -y cetestrv (Renga): exit %d, %s", status,
		rv ? excerpt(output, 200).c_str() : "removed");

	test_restore_point();
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	clean_up();
	std::string output;
	run(std::string("mkdir -p ") + kWorkDir, output);
	test_boundary();
	clean_up();

	bool clean = true;
	for (size_t i = 0; i < sizeof(kPackages) / sizeof(kPackages[0]); i++) {
		std::string command = std::string("ls ") + kSystemPackages + "/"
			+ kPackages[i] + "-*-any.hpkg " + kHomePackages + "/"
			+ kPackages[i] + "-*-any.hpkg 2>/dev/null";
		if (run(command, output) == 0 && !output.empty())
			clean = false;
	}
	report("cleaned_up", clean, "%s", clean ? "test packages, repositories "
		"and configurations removed" : output.c_str());

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	fflush(stdout);
	return sFailures == 0 ? 0 : 1;
}

/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test of package_daemon's Renga package boundary backstop (M-4,
	docs/design/renga-package-boundary.md, section 2 "Layer 2" and section
	7's daemon.backstop; PR 3). The test is a raw client: it builds its
	transactions itself and commits them through BDaemonClient (or, for an
	old client, as a hand-made message), so BPackageManager's own check is
	never involved. No network, no pkgman, no solver.

	Packages, built with "package create":
		cetestdrenga-1-100  vendor Techniix, provides renga_package and
		                    lib:libcetestdrenga: the Renga package
		cetestdrenga-2-1    vendor "Haiku Project", another packager: the
		                    foreign build of the same name
		cetestdfree-1-1     foreign, unrelated
		cetestdscript-1-1   foreign, a post-install script that leaves a
		                    marker file

	Checks (system location unless noted):
		daemon.backstop.unrelated_allowed   activating an unrelated foreign
		                                    package needs no confirmation
		daemon.backstop.no_confirmation     deactivate 1-100, activate 2-1,
		                                    no confirmation: refused with
		                                    B_TRANSACTION_RENGA_PACKAGE_
		                                    REPLACEMENT_REFUSED (1000),
		                                    nothing changed
		daemon.backstop.error_details       error package 1-100, string 1
		                                    the foreign file and origin,
		                                    string 2 the count, the message
		daemon.backstop.old_client          the same as a hand-made message
		                                    with only upstream's fields:
		                                    refused, nothing changed
		daemon.backstop.wrong_pair          a pair naming another file:
		                                    refused, nothing changed
		daemon.backstop.home_shadow         2-1 into home, nothing
		                                    deactivated: it would shadow the
		                                    system's 1-100; refused, nothing
		                                    in ~/config/packages
		daemon.backstop.exact_pair          "cetestdrenga-1-100-any.hpkg ->
		                                    cetestdrenga-2-1-any.hpkg":
		                                    committed, 2-1 active
		daemon.backstop.renga_back_allowed  2-1 back to 1-100 (foreign to
		                                    Renga) without a confirmation
		daemon.backstop.switch_off          "guard off" in the settings
		                                    file: no confirmation, accepted
		daemon.backstop.client_first_boot   a client's message with the
		                                    first-boot flag naming an
		                                    installed package: refused
		                                    (bad request), its post-install
		                                    script does not run again
		daemon.backstop.cleaned_up          the test packages are gone

	The settings file is saved and restored. Everything the test creates is
	removed again. Output format: see 3rdparty/ce/README.md.
*/


#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>

#include <Directory.h>
#include <Entry.h>
#include <Message.h>
#include <Messenger.h>
#include <Path.h>
#include <String.h>
#include <package/CommitTransactionResult.h>
#include <package/PackageDefs.h>
#include <package/ActivationTransaction.h>
#include <package/DaemonClient.h>
#include <package/DaemonDefs.h>


using namespace BPackageKit;
using BPackageKit::BPrivate::BActivationTransaction;
using BPackageKit::BPrivate::BDaemonClient;


#define SUITE "pkg_boundary"

// The new BTransactionError value and the archive field, as numbers and
// strings, so the test also builds against the old headers (to show it
// failing on the old code).
static const int32 kRefused = 1000;
static const char* kConfirmationsField = "renga confirmed replacements";

static const char* kWorkDir = "/tmp/ce-pkg-daemon-backstop";
static const char* kSystemPackages = "/boot/system/packages";
static const char* kHomePackages = "/boot/home/config/packages";
static const char* kSystemAdmin = "/boot/system/packages/administrative";
static const char* kSettingsFile = "/boot/system/settings/package-boundary";
static const char* kSavedSettings = "/tmp/ce-pkg-daemon-backstop.settings";

static const char* kRenga = "cetestdrenga-1-100-any.hpkg";
static const char* kForeign = "cetestdrenga-2-1-any.hpkg";
static const char* kFree = "cetestdfree-1-1-any.hpkg";
static const char* kScript = "cetestdscript-1-1-any.hpkg";
static const char* kScriptMarker = "/tmp/ce-pkg-daemon-backstop.ran";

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


static int
run(const std::string& command)
{
	int status = system(command.c_str());
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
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


static bool
exists(const std::string& path)
{
	return access(path.c_str(), F_OK) == 0;
}


static bool
active(const char* file, const char* directory = kSystemPackages)
{
	return exists(std::string(directory) + "/" + file);
}


//! The number of old state directories ("state_*") of the system location.
static int
count_states()
{
	int count = 0;
	BDirectory directory(kSystemAdmin);
	BEntry entry;
	while (directory.GetNextEntry(&entry) == B_OK) {
		char name[B_FILE_NAME_LENGTH];
		if (entry.GetName(name) == B_OK && strncmp(name, "state_", 6) == 0)
			count++;
	}
	return count;
}


//! cetestdscript-1-1: its post-install script touches kScriptMarker.
static bool
make_script_package(std::string& error)
{
	std::string content = std::string(kWorkDir) + "/content-cetestdscript";
	std::string script = content + "/boot/post-install/cetestdscript.sh";
	if (run("mkdir -p " + content + "/boot/post-install") != 0
		|| !write_file(script, std::string("#!/bin/sh\ntouch ")
			+ kScriptMarker + "\n")
		|| run("chmod 755 " + script) != 0) {
		error = "cannot write the post-install script";
		return false;
	}
	const char* info =
		"name\t\t\tcetestdscript\n"
		"version\t\t\t1-1\n"
		"architecture\tany\n"
		"summary\t\t\t\"Renga harness test package\"\n"
		"description\t\t\"Only used by the pkg_boundary daemon test.\"\n"
		"packager\t\t\"A porter <porter@renga.invalid>\"\n"
		"vendor\t\t\t\"Haiku Project\"\n"
		"copyrights\t\t\"2026 Renga contributors\"\n"
		"licenses\t\t\"MIT\"\n"
		"provides {\n\tcetestdscript = 1\n}\n"
		"post-install-scripts {\n\t\"boot/post-install/cetestdscript.sh\"\n"
		"}\n";
	if (!write_file(content + "/.PackageInfo", info)) {
		error = "cannot write .PackageInfo";
		return false;
	}
	if (run("package create -q -C " + content + " " + kWorkDir + "/"
			+ kScript + " >/dev/null 2>&1") != 0) {
		error = "package create cetestdscript";
		return false;
	}
	return true;
}


static bool
make_package(const char* name, const char* version, const char* vendor,
	const char* packager, const char* provides, std::string& error)
{
	std::string content = std::string(kWorkDir) + "/content-" + name + "-"
		+ version;
	if (run("mkdir -p " + content) != 0) {
		error = "mkdir " + content;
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
		"description\t\t\"Only used by the pkg_boundary daemon test.\"\n"
		"packager\t\t\"%s\"\n"
		"vendor\t\t\t\"%s\"\n"
		"copyrights\t\t\"2026 Renga contributors\"\n"
		"licenses\t\t\"MIT\"\n"
		"provides {\n\t%s = %s\n%s\n}\n",
		name, version, packager, vendor, name, providedVersion.c_str(),
		provides);
	if (!write_file(content + "/.PackageInfo", text)) {
		error = "cannot write .PackageInfo";
		return false;
	}
	std::string path = std::string(kWorkDir) + "/" + name + "-" + version
		+ "-any.hpkg";
	if (run("package create -q -C " + content + " " + path
			+ " >/dev/null 2>&1") != 0) {
		error = std::string("package create ") + name;
		return false;
	}
	return true;
}


enum ConfirmationMode {
	NO_CONFIRMATION,
	PAIR,
	OLD_CLIENT,
	FIRST_BOOT_CLIENT
		// a hand-made message with the first-boot flag; \a activate names
		// a package already in the packages directory (nothing is copied)
};


/*!	Commits one raw transaction to \a location: activates the work
	directory's \a activate (may be NULL) and deactivates \a deactivate (may
	be NULL). With PAIR the archive carries \a pair as its confirmation;
	with OLD_CLIENT the request is a hand-made message with only upstream's
	fields. Returns the client's status; the daemon's answer is in
	\a result. The transaction directory is removed again.
*/
static status_t
commit(BPackageInstallationLocation location, const char* activate,
	const char* deactivate, ConfirmationMode mode, const char* pair,
	BCommitTransactionResult& result, std::string& detail)
{
	BDaemonClient client;
	BActivationTransaction transaction;
	BDirectory directory;
	status_t error = client.CreateTransaction(location, transaction,
		directory);
	if (error != B_OK) {
		detail = std::string("CreateTransaction: ") + strerror(error);
		return error;
	}
	BEntry directoryEntry;
	BPath directoryPath;
	directory.GetEntry(&directoryEntry);
	directoryEntry.GetPath(&directoryPath);
	std::string transactionDirectory = directoryPath.Path() != NULL
		? directoryPath.Path() : "";

	if (activate != NULL && mode != FIRST_BOOT_CLIENT) {
		if (run(std::string("cp ") + kWorkDir + "/" + activate + " "
				+ transactionDirectory + "/") != 0) {
			detail = "cannot copy the package into the transaction";
			run("rm -rf " + transactionDirectory);
			return B_ERROR;
		}
	}
	if (activate != NULL)
		transaction.AddPackageToActivate(activate);
	if (deactivate != NULL)
		transaction.AddPackageToDeactivate(deactivate);

	if (mode == OLD_CLIENT || mode == FIRST_BOOT_CLIENT) {
		// what a client built against upstream's libpackage sends
		BMessage request(BPackageKit::BPrivate::B_MESSAGE_COMMIT_TRANSACTION);
		request.AddInt32("location", transaction.Location());
		request.AddInt64("change count", transaction.ChangeCount());
		request.AddString("transaction",
			transaction.TransactionDirectoryName());
		request.AddStrings("activate", transaction.PackagesToActivate());
		request.AddStrings("deactivate", transaction.PackagesToDeactivate());
		if (mode == FIRST_BOOT_CLIENT)
			request.AddBool("first boot processing", true);
		BMessenger daemon(B_PACKAGE_DAEMON_APP_SIGNATURE);
		BMessage reply;
		error = daemon.SendMessage(&request, &reply);
		if (error == B_OK && reply.what
				!= BPackageKit::BPrivate::B_MESSAGE_COMMIT_TRANSACTION_REPLY) {
			error = B_ERROR;
		}
		if (error == B_OK)
			error = result.ExtractFromMessage(reply);
	} else {
		BMessage archive;
		error = transaction.Archive(&archive);
		if (error == B_OK && mode == PAIR)
			error = archive.AddString(kConfirmationsField, pair);
		status_t readError = B_OK;
		BActivationTransaction sent(&archive, &readError);
		if (error == B_OK)
			error = readError;
		if (error == B_OK)
			error = client.CommitTransaction(sent, result);
	}
	if (error != B_OK)
		detail = std::string("commit: ") + strerror(error);

	run("rm -rf " + transactionDirectory);
	return error;
}


static std::string
describe(const BCommitTransactionResult& result)
{
	char text[640];
	snprintf(text, sizeof(text), "error %d, package \"%s\", string1 \"%s\", "
		"string2 \"%s\": %s", (int)result.Error(),
		result.ErrorPackage().String(), result.String1().String(),
		result.String2().String(), result.FullErrorMessage().String());
	return text;
}


static bool
is_refused(const BCommitTransactionResult& result)
{
	return (int32)result.Error() == kRefused;
}


//! The Renga package is active in the system and nothing else of its name.
static bool
renga_kept()
{
	return active(kRenga) && !active(kForeign)
		&& !active(kForeign, kHomePackages);
}


/*!	Brings the system location back to "1-100 active, 2-1 nowhere" after a
	check that changed it (on the old code, a refused check succeeds).
*/
static void
restore_renga()
{
	BCommitTransactionResult result;
	std::string detail;
	if (active(kForeign, kHomePackages)) {
		commit(B_PACKAGE_INSTALLATION_LOCATION_HOME, NULL, kForeign,
			NO_CONFIRMATION, NULL, result, detail);
	}
	if (active(kForeign) && !active(kRenga)) {
		commit(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, kRenga, kForeign,
			NO_CONFIRMATION, NULL, result, detail);
	} else if (active(kForeign)) {
		commit(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, NULL, kForeign,
			NO_CONFIRMATION, NULL, result, detail);
	} else if (!active(kRenga)) {
		commit(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, kRenga, NULL,
			NO_CONFIRMATION, NULL, result, detail);
	}
}


static void
clean_up()
{
	BCommitTransactionResult result;
	std::string detail;
	const char* files[] = { kForeign, kRenga, kFree, kScript };
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		if (active(files[i], kHomePackages)) {
			commit(B_PACKAGE_INSTALLATION_LOCATION_HOME, NULL, files[i],
				NO_CONFIRMATION, NULL, result, detail);
		}
		if (active(files[i])) {
			commit(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, NULL, files[i],
				NO_CONFIRMATION, NULL, result, detail);
		}
	}
	run(std::string("rm -rf ") + kWorkDir);
	unlink(kScriptMarker);
}


static void
save_settings()
{
	unlink(kSavedSettings);
	if (exists(kSettingsFile))
		run(std::string("cp ") + kSettingsFile + " " + kSavedSettings);
}


static void
restore_settings()
{
	if (exists(kSavedSettings)) {
		run(std::string("cp ") + kSavedSettings + " " + kSettingsFile);
		unlink(kSavedSettings);
	} else
		unlink(kSettingsFile);
}


/*!	A refused commit: the new error, and the system as it was (1-100 active,
	2-1 nowhere, no new old-state directory).
*/
static void
expect_refused(const char* name, BPackageInstallationLocation location,
	const char* deactivate, ConfirmationMode mode, const char* pair,
	BCommitTransactionResult* _result = NULL)
{
	restore_renga();
	int states = count_states();
	BCommitTransactionResult result;
	std::string detail;
	status_t error = commit(location, kForeign, deactivate, mode, pair,
		result, detail);
	bool unchanged = renga_kept() && count_states() == states;
	report(name, error == B_OK && is_refused(result) && unchanged,
		"%s; %s", detail.empty() ? describe(result).c_str() : detail.c_str(),
		unchanged ? "nothing changed" : "the package set changed");
	if (_result != NULL)
		*_result = result;
}


static std::string
read_text(const std::string& path)
{
	std::string text;
	FILE* file = fopen(path.c_str(), "r");
	if (file == NULL)
		return text;
	char buffer[4096];
	size_t length;
	while ((length = fread(buffer, 1, sizeof(buffer), file)) > 0)
		text.append(buffer, length);
	fclose(file);
	return text;
}


static const char* kDropinAnswerFile
	= "/boot/system/non-packaged/data/ce-harness/renga-dropin-answer";
static const char* kDropinSaved = "/tmp/ce-pkg-daemon-backstop-dropin";
	// outside kWorkDir, which clean_up() removes


/*!	Puts back what test_dropin() moved aside: the activation file and the
	image's repository configurations; also at the start of a run, after a
	run that ended in the middle (PR #97 review).
*/
static void
restore_dropin()
{
	std::string activation = std::string(kSystemAdmin)
		+ "/activated-packages";
	std::string saved = std::string(kDropinSaved) + "/activated-packages";
	if (exists(saved))
		run("mv " + saved + " " + activation);
	run(std::string("mv ") + kDropinSaved + "/repositories/* "
		"/boot/system/settings/package-repositories/ 2>/dev/null; true");
	run(std::string("rm -rf ") + kDropinSaved);
	unlink(kDropinAnswerFile);
}


/*!	daemon.dropin.kept_inactive (M-4 PR 6): the foreign cetestdrenga-2-1
	copied into /boot/system/packages while the Renga 1-100 is active, on
	a system without an activation file (as after an installation), with
	the drop-in question answered "Cancel" (the harness answer file, read
	by package_daemon only on harness images). Volume::
	KeepPendingPackagesInactive() must write the activation file: it lists
	1-100 and not 2-1, so the refused file is not activated at the next
	boot either; the file itself stays in the directory. The image's
	repositories are moved aside meanwhile (the drop-in path refreshes
	them), and the activation file is put back afterwards.
*/
static void
test_dropin()
{
	const char* kAnswerFile = kDropinAnswerFile;
	static const char* kConfigs = "/boot/system/settings/package-repositories";
	std::string activation = std::string(kSystemAdmin)
		+ "/activated-packages";
	std::string saved = std::string(kDropinSaved) + "/activated-packages";
	std::string savedConfigs = std::string(kDropinSaved) + "/repositories";
	std::string dropped = std::string(kSystemPackages) + "/" + kForeign;
	run(std::string("mkdir -p ") + kDropinSaved);

	restore_renga();
	bool ready = renga_kept()
		&& write_file(kAnswerFile, "cancel\n")
		&& run("mkdir -p " + savedConfigs + " && mv " + kConfigs + "/* "
			+ savedConfigs + "/ 2>/dev/null; true") == 0
		&& run("mv " + activation + " " + saved) == 0;

	bool written = false;
	if (ready && run(std::string("cp ") + kWorkDir + "/" + kForeign + " "
			+ kSystemPackages + "/") == 0) {
		for (int i = 0; i < 60 && !written; i++) {
			sleep(1);
			written = exists(activation);
		}
	}
	std::string text = read_text(activation);
	bool lists = text.find(kRenga) != std::string::npos
		&& text.find(kForeign) == std::string::npos;
	bool stays = exists(dropped);
	report("daemon.dropin.kept_inactive", ready && written && lists && stays,
		"%s; activation file %s, %s; %s in the packages directory",
		ready ? "1-100 active, activation file moved away, answer Cancel"
			: "not prepared",
		written ? "written" : "not written",
		lists ? "lists 1-100 and not 2-1" : "wrong contents",
		stays ? "2-1 stays" : "2-1 is gone");

	// daemon.dropin.answer_file_never_replaces (PR #97 review): the answer
	// file can only refuse; "replace" in it is refused as well
	unlink(dropped.c_str());
	sleep(2);
	bool replaceReady = write_file(kAnswerFile, "replace\n")
		&& run("rm -f " + activation) == 0;
	bool replaceWritten = false;
	if (replaceReady && run(std::string("cp ") + kWorkDir + "/" + kForeign
			+ " " + kSystemPackages + "/") == 0) {
		for (int i = 0; i < 60 && !replaceWritten; i++) {
			sleep(1);
			replaceWritten = exists(activation);
		}
	}
	text = read_text(activation);
	bool refused = text.find(kRenga) != std::string::npos
		&& text.find(kForeign) == std::string::npos && !active(kForeign, kHomePackages);
	report("daemon.dropin.answer_file_never_replaces", replaceReady
			&& replaceWritten && refused,
		"answer file \"replace\": activation file %s, %s",
		replaceWritten ? "written" : "not written",
		refused ? "2-1 not activated" : "2-1 activated");

	unlink(dropped.c_str());
	sleep(2);
	restore_dropin();
}


static void
test_backstop()
{
	std::string error;
	bool made = run(std::string("mkdir -p ") + kWorkDir) == 0
		&& make_package("cetestdrenga", "1-100", "Techniix",
			"Renga harness <harness@renga.invalid>",
			"\trenga_package = 1\n\tlib:libcetestdrenga = 1", error)
		&& make_package("cetestdrenga", "2-1", "Haiku Project",
			"A porter <porter@renga.invalid>", "\tlib:libcetestdrenga = 2",
			error)
		&& make_package("cetestdfree", "1-1", "Haiku Project",
			"A porter <porter@renga.invalid>", "", error)
		&& make_script_package(error);
	BCommitTransactionResult result;
	std::string detail;
	if (made) {
		status_t status = commit(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM,
			kRenga, NULL, NO_CONFIRMATION, NULL, result, detail);
		made = status == B_OK && result.Error() == B_TRANSACTION_OK
			&& active(kRenga);
		if (!made) {
			error = detail.empty() ? describe(result) : detail;
		}
	}
	report("daemon.backstop.setup", made, "%s", made
		? "cetestdrenga-1-100 (Renga) active in the system location"
		: error.c_str());
	if (!made)
		return;

	// over-blocking guard: an unrelated foreign package from a raw client
	status_t status = commit(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, kFree,
		NULL, NO_CONFIRMATION, NULL, result, detail);
	report("daemon.backstop.unrelated_allowed", status == B_OK
		&& result.Error() == B_TRANSACTION_OK && active(kFree),
		"activate cetestdfree-1-1 (foreign, unrelated), no confirmation: %s",
		detail.empty() ? describe(result).c_str() : detail.c_str());

	BCommitTransactionResult refused;
	expect_refused("daemon.backstop.no_confirmation",
		B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, kRenga, NO_CONFIRMATION, NULL,
		&refused);
	std::string string1 = refused.String1().String();
	bool details = is_refused(refused)
		&& refused.ErrorPackage() == kRenga
		&& string1.find(kForeign) == 0
		&& string1.find("(HaikuPorts)") != std::string::npos
		&& refused.String2() == "1"
		&& strstr(refused.FullErrorMessage().String(), "Refused to replace")
			!= NULL;
	report("daemon.backstop.error_details", details, "%s",
		describe(refused).c_str());

	expect_refused("daemon.backstop.old_client",
		B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, kRenga, OLD_CLIENT, NULL);
	expect_refused("daemon.backstop.wrong_pair",
		B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, kRenga, PAIR,
		"cetestdrenga-1-100-any.hpkg -> cetestdfree-1-1-any.hpkg");
	expect_refused("daemon.backstop.reversed_pair",
		B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, kRenga, PAIR,
		"cetestdrenga-2-1-any.hpkg -> cetestdrenga-1-100-any.hpkg");
	expect_refused("daemon.backstop.home_shadow",
		B_PACKAGE_INSTALLATION_LOCATION_HOME, NULL, NO_CONFIRMATION, NULL);

	// the exact pair
	restore_renga();
	status = commit(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, kForeign, kRenga,
		PAIR, "cetestdrenga-1-100-any.hpkg -> cetestdrenga-2-1-any.hpkg",
		result, detail);
	report("daemon.backstop.exact_pair", status == B_OK
		&& result.Error() == B_TRANSACTION_OK && active(kForeign)
		&& !active(kRenga), "\"cetestdrenga-1-100-any.hpkg -> "
		"cetestdrenga-2-1-any.hpkg\": %s, 2-1 %s",
		detail.empty() ? describe(result).c_str() : detail.c_str(),
		active(kForeign) ? "active" : "not active");

	// foreign back to Renga is no crossing
	if (active(kForeign) && !active(kRenga)) {
		status = commit(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, kRenga,
			kForeign, NO_CONFIRMATION, NULL, result, detail);
		report("daemon.backstop.renga_back_allowed", status == B_OK
			&& result.Error() == B_TRANSACTION_OK && renga_kept(),
			"2-1 -> 1-100 without a confirmation: %s",
			detail.empty() ? describe(result).c_str() : detail.c_str());
	} else {
		report("daemon.backstop.renga_back_allowed", false,
			"not run: the exact pair was not committed");
	}

	// the switch off: the daemon accepts the crossing
	restore_renga();
	save_settings();
	bool written = write_file(kSettingsFile, "guard off\n");
	status = commit(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, kForeign, kRenga,
		NO_CONFIRMATION, NULL, result, detail);
	bool switchedOff = written && status == B_OK
		&& result.Error() == B_TRANSACTION_OK && active(kForeign);
	restore_settings();
	report("daemon.backstop.switch_off", switchedOff,
		"guard off, no confirmation: %s",
		detail.empty() ? describe(result).c_str() : detail.c_str());

	// first-boot processing is the daemon's own: a client asking for it
	// with an installed package would run its setup and scripts again
	status = commit(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, kScript, NULL,
		NO_CONFIRMATION, NULL, result, detail);
	bool installed = status == B_OK && result.Error() == B_TRANSACTION_OK
		&& active(kScript);
	unlink(kScriptMarker);
	if (installed) {
		status = commit(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, kScript, NULL,
			FIRST_BOOT_CLIENT, NULL, result, detail);
		bool ran = exists(kScriptMarker);
		report("daemon.backstop.client_first_boot", status == B_OK
			&& result.Error() == B_TRANSACTION_BAD_REQUEST && !ran,
			"%s; post-install script %s",
			detail.empty() ? describe(result).c_str() : detail.c_str(),
			ran ? "ran again" : "did not run");
	} else {
		report("daemon.backstop.client_first_boot", false,
			"cetestdscript-1-1 not installed: %s",
			detail.empty() ? describe(result).c_str() : detail.c_str());
	}

	test_dropin();
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	restore_dropin();
		// a run that ended in the middle of test_dropin()
	clean_up();
	test_backstop();
	clean_up();

	bool clean = !active(kRenga) && !active(kForeign) && !active(kFree)
		&& !active(kScript) && !exists(kScriptMarker)
		&& !active(kForeign, kHomePackages) && !exists(kWorkDir)
		&& !exists(kSavedSettings);
	report("daemon.backstop.cleaned_up", clean, "%s", clean
		? "test packages and files removed" : "test packages left behind");

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	fflush(stdout);
	return sFailures == 0 ? 0 : 1;
}

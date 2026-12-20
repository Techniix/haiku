/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test (renga-* images): Renga Depot's first part (batch 12).
	HaikuDepot is shown as "Renga Depot"; its file name, signature,
	settings and server protocol stay HaikuDepot's.

	  renga_depot.window       the main window's title is "Renga Depot"
	                           and so is its first menu
	  renga_depot.update_all   that menu has "Update all…" (a Terminal with
	                           pkgman full-sync), next to "Check for
	                           updates…"
	  renga_depot.autoremove_menu  that menu has "Remove unneeded
	                           packages…" (RenkuOS #241/#242, batch 21)
	  renga_depot.source       the package list's repository column is
	                           "Source"; its labels: "Haiku", "HaikuPorts",
	                           "RengaPorts", other repositories by name
	  renga_depot.deskbar      the Deskbar's Applications entry is named
	                           "Renga Depot"
	  renga_depot.screenshots  the window (screen-renga_depot)

	M-4 PR 5 (docs/design/renga-package-boundary.md, sections 3 and 4):
	the "Renga" source label (above), and the boundary question with a
	scripted install ('Trdb', harness images only: the hook answers the
	question and confirms the result window itself, recording what they
	said). Fixtures: cetestdrenga-1-100 (Renga, provides
	lib:libcetestdrenga) installed from its file; the repository
	CETestDepot (HaikuPorts' identifier prefix) offers cetestdshadow-1-1
	(foreign, provides the same lib:).

	  renga_depot.boundary_question  installing cetestdshadow asks first
	                           (it would shadow the Renga package); the
	                           question names both; "Cancel" installs
	                           nothing
	  renga_depot.boundary_replace   "Install anyway": the result window
	                           marks the line "replaces a Renga package",
	                           the package is installed, and Depot reports
	                           the restore point ("Before replacing Renga
	                           packages, ...")

	Uses HaikuDepot's harness hook ('Trdp', harness images only).
	Output format: see 3rdparty/ce/README.md.
*/


#include <Application.h>
#include <Directory.h>
#include <File.h>
#include <FindDirectory.h>
#include <Path.h>
#include <Messenger.h>
#include <OS.h>
#include <Roster.h>
#include <String.h>

#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>


#define SUITE "renga_depot"

static const char* kSignature = "application/x-vnd.Haiku-HaikuDepot";
static const uint32 kMsgRengaHarnessReport = 'Trdp';
	// src/apps/haikudepot/HaikuDepotConstants.h
static const uint32 kMsgRengaHarnessInstall = 'Trdb';
static int sFailures = 0;

static const char* kWork = "/tmp/ce-renga-depot";
static const char* kRepoConfig
	= "/boot/system/settings/package-repositories/CETestDepot";
static const char* kRepoCache
	= "/boot/system/cache/package-repositories/CETestDepot";


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[600];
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


static BString
joined(const BMessage& message, const char* field)
{
	BString text;
	const char* value;
	for (int32 i = 0; message.FindString(field, i, &value) == B_OK; i++)
		text << (i > 0 ? " | " : "") << value;
	return text;
}


static bool
has(const BMessage& message, const char* field, const char* wanted)
{
	const char* value;
	for (int32 i = 0; message.FindString(field, i, &value) == B_OK; i++) {
		if (strcmp(value, wanted) == 0)
			return true;
	}
	return false;
}


static int
shell(const BString& command, BString* _output = NULL)
{
	BString full = command;
	full << " 2>&1";
	FILE* pipe = popen(full.String(), "r");
	if (pipe == NULL)
		return -1;
	char buffer[1024];
	size_t length;
	BString output;
	while ((length = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
		output.Append(buffer, length);
	int status = pclose(pipe);
	if (_output != NULL)
		*_output = output;
	return status;
}


static bool
make_package(const char* name, const char* vendor, const char* provides,
	BString& error, const char* version = NULL)
{
	bool renga = strcmp(vendor, "Techniix") == 0;
	if (version == NULL)
		version = renga ? "1-100" : "1-1";
	BString content;
	content << kWork << "/content-" << name << "-" << version;
	BString info;
	info << "name\t\t\t" << name << "\n"
		"version\t\t\t" << version
		<< "\narchitecture\tany\n"
		"summary\t\t\t\"Renga harness test package\"\n"
		"description\t\t\"Only used by the renga_depot test.\"\n"
		"packager\t\t\"Renga harness <harness@renga.invalid>\"\n"
		"vendor\t\t\t\"" << vendor << "\"\n"
		"copyrights\t\t\"2026 Renga contributors\"\n"
		"licenses\t\t\"MIT\"\n"
		"provides {\n\t" << name << " = 1\n" << provides << "\n}\n";
	BString output;
	if (shell(BString("mkdir -p ") << content << " " << kWork
			<< "/repo/packages",
			&output) != 0) {
		error = output;
		return false;
	}
	BFile file(BString(content).Append("/.PackageInfo").String(),
		B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
	file.Write(info.String(), info.Length());
	BString target;
	target << kWork << (renga ? "/" : "/repo/packages/") << name << "-"
		<< version << "-any.hpkg";
	if (shell(BString("package create -q -C ") << content << " " << target,
			&output) != 0) {
		error = output;
		return false;
	}
	return true;
}


//! The Renga test package installed, and CETestDepot configured.
/*!	The image's repository configurations are moved aside while the test
	runs (and back in clean_up_boundary()), so Depot reads and refreshes
	only CETestDepot: the run has no network, and the image's repositories
	would take minutes to time out.
*/
static const char* kSavedConfigs = "/tmp/ce-renga-depot-saved-repositories";


static void
restore_configs()
{
	shell(BString("if [ -d ") << kSavedConfigs << " ]; then mv "
		<< kSavedConfigs << "/* /boot/system/settings/package-repositories/ "
		"2>/dev/null; rmdir " << kSavedConfigs << "; fi");
}


static bool
setup_boundary(BString& error)
{
	restore_configs();
	shell(BString("mkdir -p ") << kSavedConfigs << " && cd "
		"/boot/system/settings/package-repositories && for f in *; do "
		"mv \"$f\" " << kSavedConfigs << "/; done");
	shell(BString("rm -rf ") << kWork);
	if (!make_package("cetestdrenga", "Techniix",
			"\trenga_package = 1\n\tlib:libcetestdrenga = 1", error)
		|| !make_package("cetestdshadow", "Haiku Project",
			"\tlib:libcetestdrenga = 1", error)
		// PR #95 review: a second Renga package, a foreign package that
		// shadows both, and a foreign build with a Renga package's name
		|| !make_package("cetestdrenga2", "Techniix",
			"\trenga_package = 1\n\tlib:libcetestdrenga2 = 1", error)
		|| !make_package("cetestdboth", "Haiku Project",
			"\tlib:libcetestdrenga = 1\n\tlib:libcetestdrenga2 = 1", error)
		|| !make_package("cetestdrenga", "Haiku Project",
			"\tlib:libcetestdrenga = 2", error, "2-1")
		// PR #97 review: a Renga package installed only in home, and a
		// foreign package that provides its library (installed to system,
		// it shadows nothing: home is searched first)
		|| !make_package("cetestdhome", "Techniix",
			"\trenga_package = 1\n\tlib:libcetestdhome = 1", error)
		|| !make_package("cetestdhshadow", "Haiku Project",
			"\tlib:libcetestdhome = 1", error)
		// M-4 PR 6: the build the repository switches to while the
		// question is open (renga_depot.plan_changed)
		|| !make_package("cetestdboth", "Haiku Project",
			"\tlib:libcetestdrenga = 1\n\tlib:libcetestdrenga2 = 1", error,
			"2-1")) {
		return false;
	}
	BString output;
	BString command;
	command << "cd " << kWork << "/repo && printf 'name CETestDepot\\n"
		"vendor \"Haiku Project\"\\nsummary \"renga_depot test\"\\n"
		"priority 1\\nbaseurl file://" << kWork << "/repo\\nidentifier "
		"tag:haikuports.org,2013:repositories/haikuports/ce-depot/x86_64\\n"
		"architecture x86_64\\n' > repo.info"
		" && package_repo create -q repo.info packages/cetestdshadow-1-1-any.hpkg"
		" packages/cetestdboth-1-1-any.hpkg packages/cetestdrenga-2-1-any.hpkg"
		" packages/cetestdhshadow-1-1-any.hpkg"
		" && sha256sum repo | cut -d' ' -f1 > repo.sha256"
		" && cp repo " << kRepoCache
		<< " && printf 'cfgversion=2\\nbaseurl=file://" << kWork << "/repo"
		"\\nidentifier=tag:haikuports.org,2013:repositories/haikuports/"
		"ce-depot/x86_64\\nurl=tag:haikuports.org,2013:repositories/"
		"haikuports/ce-depot/x86_64\\npriority=3\\n' > " << kRepoConfig
		<< " && pkgman install -y -R " << kWork
		<< "/cetestdrenga-1-100-any.hpkg " << kWork
		<< "/cetestdrenga2-1-100-any.hpkg"
		<< " && pkgman install -H -y -R " << kWork
		<< "/cetestdhome-1-100-any.hpkg";
	if (shell(command, &output) != 0) {
		error = output;
		return false;
	}
	return true;
}


static void
clean_up_boundary()
{
	shell("pkgman uninstall -y cetestdshadow; pkgman uninstall -y "
		"cetestdboth; pkgman uninstall -y cetestdrenga; pkgman uninstall -y "
		"cetestdrenga2; pkgman uninstall -y cetestdhshadow; "
		"pkgman uninstall -H -y cetestdhome");
	shell(BString("rm -rf ") << kWork << " " << kRepoConfig << " "
		<< kRepoCache);
	restore_configs();
}


/*!	Rebuilds CETestDepot with \a bothFile as its cetestdboth build and puts
	it into the repository cache directly (Depot's rerun after a question
	reads the cache without refreshing).
*/
static bool
rebuild_repository(const char* bothFile)
{
	BString command;
	command << "cd " << kWork << "/repo && rm -f repo && package_repo create "
		"-q repo.info packages/cetestdshadow-1-1-any.hpkg packages/"
		<< bothFile << " packages/cetestdrenga-2-1-any.hpkg"
		" packages/cetestdhshadow-1-1-any.hpkg"
		" && sha256sum repo | cut -d' ' -f1 > repo.sha256"
		" && cp repo " << kRepoCache;
	return shell(command) == 0;
}


/*!	Asks Depot (hook 'Trdb') to install \a name as its Install button
	does, with the boundary question answered \a answer ("cancel" or
	"replace"), and waits until Depot reports the outcome (up to two
	minutes): the reply of 'Trdp' then has "boundary_done".
*/
static BMessage
scripted_install(const char* name, const char* answer)
{
	BMessage request(kMsgRengaHarnessInstall);
	request.AddString("name", name);
	request.AddString("answer", answer);
	BMessage reply;
	// Depot reads the repositories in the background after its window
	// appears: ask again until the package is in its model (up to five
	// minutes)
	bool started = false;
	for (int i = 0; i < 300 && !started; i++) {
		reply.MakeEmpty();
		started = BMessenger(kSignature).SendMessage(&request, &reply,
				2000000, 2000000) == B_OK
			&& reply.GetBool("started", false);
		if (!started) {
			if (i % 10 == 9) {
				printf("CE-INFO renga_depot: %s not started yet (reply 0x%08"
					B_PRIx32 ", window %s)\n", name, reply.what,
					reply.GetBool("window_busy", false) ? "busy" : "free");
				fflush(stdout);
			}
			snooze(1000000);
		}
	}
	reply.MakeEmpty();
	if (!started)
		return reply;
	for (int i = 0; i < 120; i++) {
		snooze(1000000);
		BMessage report(kMsgRengaHarnessReport);
		reply.MakeEmpty();
		status_t sent = BMessenger(kSignature).SendMessage(&report, &reply,
			1000000, 5000000);
		if (sent == B_OK && reply.GetBool("boundary_done", false))
			return reply;
		if (i == 15) {
			// what Depot shows while the outcome does not come
			printf("CE-HOST screenshot renga_depot_wait_%s\n", answer);
			fflush(stdout);
		}
		if (i % 10 == 9) {
			printf("CE-INFO renga_depot: waiting for the install of %s "
				"(%s): %s, reply 0x%08" B_PRIx32 ", window %s, question "
				"\"%.60s\"\n", name, answer, strerror(sent), reply.what,
				reply.GetBool("window_busy", false) ? "busy" : "free",
				reply.GetString("boundary_question", ""));
			fflush(stdout);
		}
	}
	return reply;
}


static void
test_boundary()
{
	bool installed = access("/boot/system/packages/"
		"cetestdrenga-1-100-any.hpkg", F_OK) == 0;

	BMessage reply = scripted_install("cetestdshadow", "cancel");
	BString question = reply.GetString("boundary_question", "");
	bool shadowActive = access("/boot/system/packages/"
		"cetestdshadow-1-1-any.hpkg", F_OK) == 0;
	report("boundary_question", installed && question.FindFirst(
			"cetestdshadow") >= 0 && question.FindFirst("cetestdrenga") >= 0
			&& !shadowActive,
		"Renga package %s; question \"%s\"; %s", installed ? "installed"
			: "missing", question.String(),
		shadowActive ? "installed anyway" : "nothing installed");

	reply = scripted_install("cetestdshadow", "replace");
	shadowActive = access("/boot/system/packages/"
		"cetestdshadow-1-1-any.hpkg", F_OK) == 0;
	BString lines;
	const char* line;
	for (int32 i = 0; reply.FindString("boundary_result_line", i, &line)
			== B_OK; i++) {
		lines << line << " | ";
	}
	BString restorePoint = reply.GetString("boundary_restore_point", "");
	report("boundary_replace", shadowActive
			&& lines.FindFirst("replaces a Renga package") >= 0
			&& restorePoint.FindFirst("Before replacing Renga packages, ")
				>= 0,
		"%s; result window: %s; restore point: \"%s\"",
		shadowActive ? "installed" : "not installed", lines.String(),
		restorePoint.String());

	// renga_depot.boundary_two_renga (PR #95 review, finding 1): a foreign
	// package that shadows two Renga packages; "Install anyway" must allow
	// both, and the plan confirms exactly the two pairs
	shell("pkgman uninstall -y cetestdshadow");
	reply = scripted_install("cetestdboth", "replace");
	bool bothActive = access("/boot/system/packages/"
		"cetestdboth-1-1-any.hpkg", F_OK) == 0;
	BString pairs;
	int32 pairCount = 0;
	const char* pair;
	for (int32 i = 0; reply.FindString("boundary_pair", i, &pair) == B_OK;
			i++) {
		pairs << pair << " | ";
		pairCount++;
	}
	report("boundary_two_renga", bothActive && pairCount == 2
			&& pairs.FindFirst("cetestdrenga-1-100-any.hpkg -> "
				"cetestdboth-1-1-any.hpkg") >= 0
			&& pairs.FindFirst("cetestdrenga2-1-100-any.hpkg -> "
				"cetestdboth-1-1-any.hpkg") >= 0,
		"%s; confirmed pairs: %s", bothActive ? "installed" : "not installed",
		pairs.String());

	// renga_depot.renga_label_kept (PR #95 review, finding 3): CETestDepot
	// also offers a foreign cetestdrenga-2-1; the list still shows the
	// installed Renga package's source as "Renga"
	BMessage request(kMsgRengaHarnessReport);
	request.AddString("package", "cetestdrenga");
	reply.MakeEmpty();
	BMessenger(kSignature).SendMessage(&request, &reply, 2000000, 5000000);
	BString source = reply.GetString("package_source", "");
	report("renga_label_kept", source == "Renga",
		"cetestdrenga (installed 1-100 Renga, CETestDepot offers a foreign "
		"2-1): Source \"%s\"", source.String());

	// renga_depot.plan_changed (M-4 PR 6): the repository changes between
	// the question and the install; the plan then confirms a pair that
	// was not answered for (cetestdboth-2-1 instead of 1-1) and is refused
	// with nothing installed
	shell("pkgman uninstall -y cetestdboth");
	BMessage waitRequest(kMsgRengaHarnessInstall);
	waitRequest.AddString("name", "cetestdboth");
	waitRequest.AddString("answer", "wait");
	reply.MakeEmpty();
	BMessenger(kSignature).SendMessage(&waitRequest, &reply, 2000000,
		2000000);
	bool asked = false;
	for (int i = 0; i < 120 && !asked; i++) {
		snooze(1000000);
		BMessage report(kMsgRengaHarnessReport);
		reply.MakeEmpty();
		asked = BMessenger(kSignature).SendMessage(&report, &reply, 1000000,
				5000000) == B_OK
			&& strlen(reply.GetString("boundary_question", "")) > 0;
	}
	bool rebuilt = asked && rebuild_repository("cetestdboth-2-1-any.hpkg");
	BMessage resume(kMsgRengaHarnessInstall);
	resume.AddString("name", "cetestdboth");
	resume.AddString("answer", "replace");
	resume.AddBool("resume", true);
	reply.MakeEmpty();
	BMessenger(kSignature).SendMessage(&resume, &reply, 2000000, 2000000);
	reply.MakeEmpty();
	for (int i = 0; i < 180; i++) {
		snooze(1000000);
		BMessage report(kMsgRengaHarnessReport);
		reply.MakeEmpty();
		if (BMessenger(kSignature).SendMessage(&report, &reply, 1000000,
				5000000) == B_OK && reply.GetBool("boundary_done", false)) {
			break;
		}
	}
	BString error = reply.GetString("boundary_error", "");
	bool anyBoth = access("/boot/system/packages/cetestdboth-1-1-any.hpkg",
			F_OK) == 0
		|| access("/boot/system/packages/cetestdboth-2-1-any.hpkg", F_OK) == 0;
	report("plan_changed", asked && rebuilt && !anyBoth
			&& error.FindFirst("cetestdboth-2-1") >= 0,
		"asked %s, repository changed %s; %s; error \"%s\"",
		asked ? "yes" : "no", rebuilt ? "yes" : "no",
		anyBoth ? "installed anyway" : "nothing installed", error.String());
	rebuild_repository("cetestdboth-1-1-any.hpkg");

	// renga_depot.home_renga_system_install (PR #97 review, finding 1): a
	// Renga package active only in home; Depot installs a foreign package
	// providing its library to system. Home is searched first, so this
	// shadows nothing: no question (answered "cancel" if one came), the
	// package installed, the home package still there
	reply = scripted_install("cetestdhshadow", "cancel");
	bool homeInstalled = access("/boot/system/packages/"
		"cetestdhshadow-1-1-any.hpkg", F_OK) == 0;
	bool homeKept = access("/boot/home/config/packages/"
		"cetestdhome-1-100-any.hpkg", F_OK) == 0;
	BString homeQuestion = reply.GetString("boundary_question", "");
	report("home_renga_system_install", homeInstalled && homeKept
			&& homeQuestion.IsEmpty(),
		"cetestdhshadow %s in system; cetestdhome-1-100 %s in home; "
		"question \"%s\"; error \"%s\"",
		homeInstalled ? "installed" : "not installed",
		homeKept ? "kept" : "gone", homeQuestion.String(),
		reply.GetString("boundary_error", ""));
}


int
main()
{
	BApplication app("application/x-vnd.Renga-renga-depot-test");
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	entry_ref ref;
	if (be_roster->FindApp(kSignature, &ref) != B_OK) {
		printf("CE-INFO no HaikuDepot on this image, nothing to test\n");
		printf("CE-SUITE %s DONE failures=0\n", SUITE);
		return 0;
	}

	// HaikuDepot asks once whether it may send usage data, in a modal
	// alert that blocks its application thread: answer it beforehand
	// (No), as the Settings window would store it
	{
		BPath path;
		find_directory(B_USER_SETTINGS_DIRECTORY, &path, true);
		path.Append("HaikuDepot");
		create_directory(path.Path(), 0755);
		path.Append("main_settings");
		BMessage settings;
		BFile file(path.Path(), B_READ_WRITE | B_CREATE_FILE);
		settings.Unflatten(&file);
		if (!settings.HasBool("can share anonymous usage data")) {
			settings.AddBool("can share anonymous usage data", false);
			file.Seek(0, SEEK_SET);
			file.SetSize(0);
			settings.Flatten(&file);
		}
	}

	// M-4 PR 5: the boundary fixtures, before Depot reads the repositories
	BString setupError;
	bool fixtures = setup_boundary(setupError);
	report("boundary_setup", fixtures, "%s", fixtures
		? "cetestdrenga-1-100 installed, CETestDepot configured"
		: setupError.String());

	bool wasRunning = be_roster->IsRunning(kSignature);
	team_id team = -1;
	if (!wasRunning)
		be_roster->Launch(kSignature, (BMessage*)NULL, &team);
	else
		team = be_roster->TeamFor(kSignature);

	// the main window appears once the local repositories are read; at
	// most a minute, with a line every few seconds (the harness takes a
	// minute and a half without output for a stall)
	BMessage reply;
	status_t sent = B_ERROR;
	for (int attempt = 0; attempt < 30; attempt++) {
		snooze(1000000);
		BMessenger depot(kSignature);
		BMessage request(kMsgRengaHarnessReport);
		reply.MakeEmpty();
		sent = depot.SendMessage(&request, &reply, 500000, 1000000);
		if (sent == B_OK && reply.what == B_REPLY && reply.HasString("title"))
			break;
		if (attempt % 5 == 4) {
			printf("CE-INFO renga_depot: waiting for the window (%s, reply "
				"0x%08" B_PRIx32 ")\n", strerror(sent), reply.what);
			fflush(stdout);
		}
	}

	const char* title = reply.GetString("title", "");
	report("window", strcmp(title, "Renga Depot") == 0
			&& strcmp(reply.GetString("menu", ""), "Renga Depot") == 0,
		"team %d, title \"%s\", first menu \"%s\" (last request: %s)",
		(int)team, title, reply.GetString("menu", ""), strerror(sent));

	report("update_all", has(reply, "menu_item", "Update all…")
			&& has(reply, "menu_item", "Check for updates…"),
		"menu: %s", joined(reply, "menu_item").String());

	report("autoremove_menu",
		has(reply, "menu_item", "Remove unneeded packages…"),
		"menu: %s", joined(reply, "menu_item").String());

	BString sources = joined(reply, "source");
	report("source", has(reply, "column", "Source")
			&& !has(reply, "column", "Repository")
			&& sources == "Haiku | HaikuPorts | Renga | my-repo",
		"columns: %s; labels for Haiku, haikuports_x86_64, RengaPorts, "
		"my-repo: %s", joined(reply, "column").String(), sources.String());

	bool link = access("/boot/system/data/deskbar/menu/Applications/"
		"Renga Depot", F_OK) == 0;
	bool oldLink = access("/boot/system/data/deskbar/menu/Applications/"
		"HaikuDepot", F_OK) == 0;
	report("deskbar", link && !oldLink, "\"Renga Depot\" entry %s, "
		"\"HaikuDepot\" entry %s", link ? "present" : "missing",
		oldLink ? "still there" : "gone");

	printf("CE-HOST screenshot renga_depot\n");
	fflush(stdout);
	snooze(1500000);
	report("screenshots", reply.HasString("title"), "screen-renga_depot");

	if (fixtures)
		test_boundary();

	if (!wasRunning && team >= 0) {
		BMessenger(kSignature).SendMessage(B_QUIT_REQUESTED);
		for (int i = 0; i < 40 && be_roster->IsRunning(kSignature); i++)
			snooze(250000);
		if (be_roster->IsRunning(kSignature))
			kill_team(team);
	}

	clean_up_boundary();

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	fflush(stdout);
	return sFailures != 0;
}

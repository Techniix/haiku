/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test of the Renga package boundary's rules (M-4,
	docs/design/renga-package-boundary.md, section 7, "Unit tests"), run
	against RengaBoundary in libpackage directly: BPackageInfo values built
	in memory, no solver, no repository, nothing installed. One check each
	for the identity rule (the marker and the transition rule), Origin(),
	the crossing rules 1 to 4 with their exceptions and the allowed cases,
	the image's list of system package names, the switch's settings and
	the confirmation pairs. For package_daemon's backstop (PR 3): the pair
	matching it applies to a transaction's crossings
	(RengaBoundary::CountUnconfirmed()) and the confirmations' archive in
	BActivationTransaction, an old client's archive without them included.

	Two checks look at the image itself:
		marker.coverage     every package in /boot/system/packages built from
		                    this tree carries the marker, and every other
		                    package of vendor Techniix (RengaPorts) carries it
		                    or counts as Renga's through the transition rule;
		                    the latter ("Renga (unmarked)") are listed
		marker.system_list  the haiku package's list of system package
		                    names exists, names haiku and haiku_loader, every
		                    name on it is an installed, marked package, and
		                    every installed package this tree built (vendor
		                    Techniix, packager the build system) is on it

	Output format: see 3rdparty/ce/README.md.
*/


#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <Directory.h>
#include <Entry.h>
#include <FindDirectory.h>
#include <Message.h>
#include <Path.h>
#include <String.h>
#include <StringList.h>
#include <package/ActivationTransaction.h>
#include <package/PackageInfo.h>
#include <package/manager/RengaBoundary.h>


using BPackageKit::BPackageInfo;
using BPackageKit::BPrivate::BActivationTransaction;
using BPackageKit::BPrivate::RengaBoundary;


#define SUITE "pkg_boundary"


typedef RengaBoundary::Package Package;
typedef RengaBoundary::PackageList PackageList;
typedef RengaBoundary::CrossingList CrossingList;

static const int32 kSystem = RengaBoundary::LOCATION_SYSTEM;
static const int32 kHome = RengaBoundary::LOCATION_HOME;

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[512];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);

	for (char* c = detail; *c != '\0'; c++) {
		if (*c == '\n' || *c == '\r')
			*c = ' ';
	}
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


/*!	A package info for the tests: \a extra holds whole lines (flags,
	requires, replaces, conflicts); \a provides the provides block's lines
	besides the package's own name.
*/
static BPackageInfo*
make(const char* name, const char* version, const char* vendor,
	const char* packager, const char* provides = "", const char* extra = "")
{
	BString text;
	text << "name " << name << "\n"
		<< "version " << version << "\n"
		<< "architecture any\n"
		<< "summary \"boundary test package\"\n"
		<< "description \"A package of the pkg_boundary unit test.\"\n"
		<< "packager \"" << packager << "\"\n"
		<< "vendor \"" << vendor << "\"\n"
		<< "copyrights { \"2026 Renga contributors\" }\n"
		<< "licenses { MIT }\n"
		<< "provides {\n\t" << name << " = " << version << "\n"
		<< provides << "\n}\n"
		<< extra << "\n";

	BPackageInfo* info = new BPackageInfo;
	status_t error = info->ReadFromConfigString(text);
	if (error != B_OK || info->InitCheck() != B_OK) {
		printf("CE-TEST %s.fixture_%s FAIL package info did not parse: %s\n",
			SUITE, name, strerror(error));
		sFailures++;
	}
	return info;
}


// Fixtures (the names follow section 7's harness fixtures).
static BPackageInfo* sRenga;			// cetestrenga-1-100, marked
static BPackageInfo* sRenga101;			// cetestrenga-1-101, marked
static BPackageInfo* sPortsRenga;		// cetestrenga-2-1, HaikuPorts
static BPackageInfo* sFree;				// cetestfree-2-1, foreign
static BPackageInfo* sFreeOld;			// cetestfree-1-1, foreign
static BPackageInfo* sConflictsOld;		// foreign, conflicts cetestrenga < 2
static BPackageInfo* sConflictsNew;		// foreign, conflicts cetestrenga >= 2
static BPackageInfo* sOther;			// cetestother-1-1, foreign
static BPackageInfo* sShadow;			// cetestshadow-1-1, lib: of renga
static BPackageInfo* sReplacer;			// foreign, replaces cetestrenga
static BPackageInfo* sConflicter;		// foreign, conflicts cetestrenga
static BPackageInfo* sRengaConflicts;	// marked, conflicts cetestvictim
static BPackageInfo* sVictim;			// foreign cetestvictim
static BPackageInfo* sRengaReplaces;	// marked cetestnew, replaces renga
static BPackageInfo* sSystemRenga;		// marked, system_package, cmd:
static BPackageInfo* sCmdForeign;		// foreign, the same cmd:
static BPackageInfo* sNeighbourOld;		// foreign, shares lib:, 1-1
static BPackageInfo* sNeighbourNew;		// foreign, shares lib:, 2-1
static BPackageInfo* sForeignLoader;	// foreign haiku_loader
static BPackageInfo* sRengaNeedsDep;	// marked, requires lib:libcetestdep
static BPackageInfo* sDepOld;			// foreign cetestdep-1-1, provides it
static BPackageInfo* sDepNew;			// foreign cetestdep-2-1, provides it


static void
make_fixtures()
{
	const char* ports = "Haiku Project";
	sRenga = make("cetestrenga", "1-100", "Techniix", "Renga harness",
		"\trenga_package = 1\n\tlib:libcetestrenga = 1");
	sRenga101 = make("cetestrenga", "1-101", "Techniix", "Renga harness",
		"\trenga_package = 1\n\tlib:libcetestrenga = 1");
	sPortsRenga = make("cetestrenga", "2-1", ports, "A porter",
		"\tlib:libcetestrenga = 2");
	sFree = make("cetestfree", "2-1", ports, "A porter");
	sFreeOld = make("cetestfree", "1-1", ports, "A porter");
	sConflictsOld = make("cetestvconf", "1-1", ports, "A porter", "",
		"conflicts {\n\tcetestrenga < 2\n}");
	sConflictsNew = make("cetestvconf", "2-1", ports, "A porter", "",
		"conflicts {\n\tcetestrenga >= 2\n}");
	sOther = make("cetestother", "1-1", ports, "A porter");
	sShadow = make("cetestshadow", "1-1", ports, "A porter",
		"\tlib:libcetestrenga = 1");
	sReplacer = make("cetestrepl", "1-1", ports, "A porter", "",
		"replaces {\n\tcetestrenga\n}");
	sConflicter = make("cetestconf", "1-1", ports, "A porter", "",
		"conflicts {\n\tcetestrenga\n}");
	sRengaConflicts = make("cetestrc", "1-100", "Techniix", "Renga harness",
		"\trenga_package = 1", "conflicts {\n\tcetestvictim\n}");
	sVictim = make("cetestvictim", "1-1", ports, "A porter");
	sRengaReplaces = make("cetestnew", "1-100", "Techniix", "Renga harness",
		"\trenga_package = 1", "replaces {\n\tcetestrenga\n}");
	sSystemRenga = make("cetestsys", "1-100", "Techniix", "Renga harness",
		"\trenga_package = 1\n\tcmd:cetestcmd", "flags system_package");
	sCmdForeign = make("cetestcmdpkg", "1-1", ports, "A porter",
		"\tcmd:cetestcmd");
	sNeighbourOld = make("cetestnb", "1-1", ports, "A porter",
		"\tlib:libcetestrenga = 1");
	sNeighbourNew = make("cetestnb", "2-1", ports, "A porter",
		"\tlib:libcetestrenga = 1");
	sForeignLoader = make("haiku_loader", "r1~beta5_hrev58000-1", ports,
		"The Haiku build system");
	sRengaNeedsDep = make("cetestuser", "1-100", "Techniix", "Renga harness",
		"\trenga_package = 1", "requires {\n\tlib:libcetestdep >= 1\n}");
	sDepOld = make("cetestdep", "1-1", ports, "A porter",
		"\tlib:libcetestdep = 1");
	sDepNew = make("cetestdep", "2-1", ports, "A porter",
		"\tlib:libcetestdep = 2");
}


// A list of packages: info, location pairs, ended by END.
#define END ((const BPackageInfo*)NULL)

static void
fill(PackageList& list, const BPackageInfo* first, ...)
{
	list.MakeEmpty();
	va_list args;
	va_start(args, first);
	for (const BPackageInfo* info = first; info != NULL;
			info = va_arg(args, const BPackageInfo*)) {
		int32 location = va_arg(args, int);
		list.AddItem(new Package(info, location));
	}
	va_end(args);
}


static BString
describe(const CrossingList& crossings)
{
	BString text;
	for (int32 i = 0; i < crossings.CountItems(); i++) {
		const RengaBoundary::Crossing* crossing = crossings.ItemAt(i);
		if (i > 0)
			text << "; ";
		text << "rule " << crossing->rule << ": "
			<< (crossing->renga != NULL
				? crossing->renga->info->CanonicalFileName().String()
				: "(listed name)")
			<< " <- " << crossing->foreign->info->CanonicalFileName();
	}
	return text.IsEmpty() ? BString("none") : text;
}


//! Exactly \a count crossings, all with \a rule and \a renga's name.
static void
expect(const char* name, const PackageList& active,
	const PackageList& deactivated, const PackageList& activated,
	int32 count, int32 rule, const BStringList* names = NULL)
{
	CrossingList crossings(10);
	status_t error = RengaBoundary::FindCrossings(active, deactivated,
		activated, names, crossings);
	bool pass = error == B_OK && crossings.CountItems() == count;
	for (int32 i = 0; pass && i < crossings.CountItems(); i++)
		pass = crossings.ItemAt(i)->rule == rule;
	report(name, pass, "%" B_PRId32 " crossing(s), want %" B_PRId32
		" (rule %" B_PRId32 "): %s", crossings.CountItems(), count, rule,
		describe(crossings).String());
}


static void
test_identity()
{
	report("unit.identity.marker",
		RengaBoundary::HasMarker(*sRenga)
			&& RengaBoundary::IsRengaPackage(*sRenga)
			&& !RengaBoundary::IsRengaByTransitionRule(*sRenga),
		"a package providing renga_package is Renga's, not by the "
		"transition rule");
	BPackageInfo* markerTwo = make("cetestm2", "1-1", "Someone", "Someone",
		"\trenga_package = 2");
	BPackageInfo* markerCompat = make("cetestmc", "1-1", "Someone", "Someone",
		"\trenga_package = 1 compat >= 1");
	report("unit.identity.marker_any_version",
		RengaBoundary::HasMarker(*markerTwo)
			&& RengaBoundary::HasMarker(*markerCompat),
		"renga_package = 2 and renga_package = 1 compat >= 1 are the marker "
		"too (the tools do not read its version)");
	delete markerTwo;
	delete markerCompat;
	report("unit.identity.foreign",
		!RengaBoundary::IsRengaPackage(*sPortsRenga),
		"a HaikuPorts package of the same name is not Renga's");

	BPackageInfo* vendorOnly = make("cetestvnd", "1-1", "Techniix",
		"Renga build VM");
	report("unit.transition.vendor_alone_not_renga",
		!RengaBoundary::IsRengaPackage(*vendorOnly),
		"vendor Techniix alone (a stock recipe built in the build VM) is "
		"not Renga's");
	BPackageInfo* systemFlag = make("cetestflag", "1-1", "Techniix",
		"Renga build VM", "", "flags system_package");
	BPackageInfo* buildSystem = make("cetestbuilt", "1-1", "Techniix",
		"The Haiku build system");
	BPackageInfo* needsRenga = make("cetestneeds", "1-100", "Techniix",
		"Renga build VM", "", "requires {\n\trenga >= 1\n}");
	report("unit.transition.recognised",
		RengaBoundary::IsRengaByTransitionRule(*systemFlag)
			&& RengaBoundary::IsRengaByTransitionRule(*buildSystem)
			&& RengaBoundary::IsRengaByTransitionRule(*needsRenga)
			&& RengaBoundary::IsRengaPackage(*needsRenga),
		"unmarked vendor Techniix with system_package, with the build "
		"system as packager, and with requires renga each count");
	BPackageInfo* portsNeedsRenga = make("cetestpneeds", "1-1",
		"Haiku Project", "A porter", "", "requires {\n\trenga >= 1\n}");
	BPackageInfo* lowerVendor = make("cetestlower", "1-1", "techniix",
		"The Haiku build system", "", "flags system_package");
	report("unit.transition.vendor_exact",
		!RengaBoundary::IsRengaPackage(*portsNeedsRenga)
			&& !RengaBoundary::IsRengaPackage(*lowerVendor),
		"requires renga under another vendor, and vendor \"techniix\", "
		"do not count");
	delete vendorOnly;
	delete systemFlag;
	delete buildSystem;
	delete needsRenga;
	delete portsNeedsRenga;
	delete lowerVendor;
}


static void
check_origin(const char* name, const BPackageInfo& info,
	const char* identifier, bool localFile, const char* want)
{
	BString got = RengaBoundary::Origin(info, identifier, localFile);
	report(name, got == want, "Origin() \"%s\", want \"%s\"", got.String(),
		want);
}


static void
test_origin()
{
	const char* haiku = "tag:haiku-os.org,2001:repositories/haiku/r1beta5/"
		"x86_64";
	const char* haikuPorts = "tag:haikuports.org,2013:repositories/"
		"haikuports/master/x86_64";
	const char* renga = "tag:techniix.github.io,2026:RengaPorts/x86_64";

	check_origin("unit.origin.renga", *sRenga, haikuPorts, false, "Renga");
	check_origin("unit.origin.renga_local_file", *sRenga, "", true, "Renga");
	BPackageInfo* unmarked = make("cetestold", "1-100", "Techniix",
		"Renga build VM", "", "requires {\n\trenga >= 1\n}");
	check_origin("unit.origin.renga_unmarked", *unmarked, renga, false,
		"Renga (unmarked)");
	check_origin("unit.origin.haiku", *sForeignLoader, haiku, false,
		"Haiku");
	check_origin("unit.origin.haiku_installed", *sForeignLoader, "", false,
		"Haiku");
	check_origin("unit.origin.haikuports", *sPortsRenga, haikuPorts, false,
		"HaikuPorts");
	check_origin("unit.origin.haikuports_installed", *sPortsRenga, "",
		false, "HaikuPorts");
	BPackageInfo* strayInRenga = make("cetestvnd", "1-1", "Techniix",
		"Renga build VM");
	check_origin("unit.origin.other_in_renga_repository", *strayInRenga,
		renga, false, "other (Techniix)");
	BPackageInfo* third = make("cetestthird", "1-1", "Someone Else",
		"Someone");
	check_origin("unit.origin.other_vendor", *third, "", false,
		"other (Someone Else)");
	check_origin("unit.origin.other_local_file", *sPortsRenga, "", true,
		"other (local file)");
	delete unmarked;
	delete strayInRenga;
	delete third;
}


static void
test_rules()
{
	PackageList active(10), deactivated(10), activated(10);

	// Rule 1: a foreign package with r's name.
	fill(active, sRenga, kSystem, END);
	fill(deactivated, sRenga, kSystem, END);
	fill(activated, sPortsRenga, kSystem, END);
	expect("unit.rule1.same_name", active, deactivated, activated, 1,
		RengaBoundary::RULE_SAME_NAME);

	// Rule 2: replacement under another name, three ways.
	fill(activated, sReplacer, kSystem, END);
	expect("unit.rule2.replaces", active, deactivated, activated, 1,
		RengaBoundary::RULE_REPLACED_UNDER_OTHER_NAME);
	fill(activated, sConflicter, kSystem, END);
	expect("unit.rule2.foreign_conflicts", active, deactivated, activated, 1,
		RengaBoundary::RULE_REPLACED_UNDER_OTHER_NAME);
	fill(active, sRengaConflicts, kSystem, END);
	fill(deactivated, sRengaConflicts, kSystem, END);
	fill(activated, sVictim, kSystem, END);
	expect("unit.rule2.renga_conflicts", active, deactivated, activated, 1,
		RengaBoundary::RULE_REPLACED_UNDER_OTHER_NAME);

	// Versioned conflicts use the plain operator semantics.
	fill(active, sRenga, kSystem, END);
	fill(deactivated, sRenga, kSystem, END);
	fill(activated, sConflictsOld, kSystem, END);
	expect("unit.rule2.versioned_conflict_matches", active, deactivated,
		activated, 1, RengaBoundary::RULE_REPLACED_UNDER_OTHER_NAME);
	fill(activated, sConflictsNew, kSystem, END);
	expect("unit.rule2.versioned_conflict_other_version", active,
		deactivated, activated, 1,
		RengaBoundary::RULE_REMOVED_BY_FOREIGN_INSTALL);

	// Rule 3 is not added when rule 1 named r, even with a second foreign
	// package activated.
	fill(activated, sPortsRenga, kSystem, sFree, kSystem, END);
	expect("unit.rule3.not_after_rule1", active, deactivated, activated, 1,
		RengaBoundary::RULE_SAME_NAME);
	// An update of a foreign package already active is no foreign install.
	fill(active, sRenga, kSystem, sFreeOld, kSystem, END);
	fill(deactivated, sRenga, kSystem, sFreeOld, kSystem, END);
	fill(activated, sFree, kSystem, END);
	expect("unit.rule3.foreign_update_not_counted", active, deactivated,
		activated, 0, 0);

	// Rule 3 (PR 2 decision): an update of a foreign package that the
	// Renga package depends on counts, so a solver that drops the Renga
	// package because its dependency changed is stopped; the same update
	// that keeps the Renga package is fine.
	fill(active, sRengaNeedsDep, kSystem, sDepOld, kSystem, END);
	fill(deactivated, sRengaNeedsDep, kSystem, sDepOld, kSystem, END);
	fill(activated, sDepNew, kSystem, END);
	expect("unit.rule3.foreign_dependency_update", active, deactivated,
		activated, 1, RengaBoundary::RULE_REMOVED_BY_FOREIGN_INSTALL);
	fill(deactivated, sDepOld, kSystem, END);
	expect("unit.allowed.foreign_dependency_update_kept", active,
		deactivated, activated, 0, 0);

	// Rule 3: removed by a foreign install, one pair per foreign package.
	fill(active, sRenga, kSystem, END);
	fill(deactivated, sRenga, kSystem, END);
	fill(activated, sFree, kSystem, sOther, kSystem, END);
	{
		CrossingList crossings(10);
		RengaBoundary::FindCrossings(active, deactivated, activated, NULL,
			crossings);
		bool pass = crossings.CountItems() == 2;
		for (int32 i = 0; pass && i < 2; i++) {
			const RengaBoundary::Crossing* crossing = crossings.ItemAt(i);
			pass = crossing->rule
					== RengaBoundary::RULE_REMOVED_BY_FOREIGN_INSTALL
				&& crossing->renga->info == sRenga
				&& crossing->foreign->info == (i == 0 ? sFree : sOther);
		}
		report("unit.rule3.pairs", pass, "want cetestrenga with cetestfree "
			"and with cetestother: %s", describe(crossings).String());
	}

	// Rule 3's "takes r's place": a Renga package of r's name, or one
	// that lists r in replaces; then a foreign package beside it is fine.
	fill(activated, sRenga101, kSystem, sFree, kSystem, END);
	expect("unit.rule3.taken_place_same_name", active, deactivated,
		activated, 0, 0);
	fill(activated, sRengaReplaces, kSystem, sFree, kSystem, END);
	expect("unit.rule3.taken_place_replaces", active, deactivated,
		activated, 0, 0);

	// Rule 4: shadows.
	fill(active, sRenga, kSystem, END);
	deactivated.MakeEmpty();
	fill(activated, sShadow, kSystem, END);
	expect("unit.rule4.shadow_provides", active, deactivated, activated, 1,
		RengaBoundary::RULE_SHADOW);
	fill(activated, sPortsRenga, kHome, END);
	expect("unit.rule4.home_shadows_system", active, deactivated, activated,
		1, RengaBoundary::RULE_SHADOW);
	fill(active, sRenga, kHome, END);
	fill(activated, sShadow, kSystem, END);
	expect("unit.rule4.system_does_not_shadow_home", active, deactivated,
		activated, 0, 0);

	// A Renga package activated by the same transaction is shadowed too.
	active.MakeEmpty();
	fill(activated, sRenga101, kSystem, sShadow, kSystem, END);
	expect("unit.rule4.renga_activated_shadowed", active, deactivated,
		activated, 1, RengaBoundary::RULE_SHADOW);

	// Rule 4's exceptions: a same-location system_package r ...
	fill(active, sSystemRenga, kSystem, END);
	fill(activated, sCmdForeign, kSystem, END);
	expect("unit.rule4.system_package_same_location_allowed", active,
		deactivated, activated, 0, 0);
	// ... but home over system counts whatever the flag;
	fill(activated, sCmdForeign, kHome, END);
	expect("unit.rule4.system_package_from_home_shadows", active,
		deactivated, activated, 1, RengaBoundary::RULE_SHADOW);
	// an existing neighbour updated is no shadow, a new one is.
	fill(active, sRenga, kSystem, sNeighbourOld, kSystem, END);
	fill(deactivated, sNeighbourOld, kSystem, END);
	fill(activated, sNeighbourNew, kSystem, END);
	expect("unit.rule4.existing_neighbour_allowed", active, deactivated,
		activated, 0, 0);
	// A neighbour only counts in its own location.
	fill(active, sRenga, kSystem, sNeighbourOld, kHome, END);
	fill(deactivated, sNeighbourOld, kHome, END);
	fill(activated, sNeighbourNew, kSystem, END);
	expect("unit.rule4.neighbour_other_location_shadows", active,
		deactivated, activated, 1, RengaBoundary::RULE_SHADOW);
	deactivated.MakeEmpty();
	fill(active, sRenga, kSystem, END);
	expect("unit.rule4.new_neighbour_shadows", active, deactivated,
		activated, 1, RengaBoundary::RULE_SHADOW);

	// Allowed: a plain removal, Renga to Renga, foreign to Renga.
	fill(active, sRenga, kSystem, END);
	fill(deactivated, sRenga, kSystem, END);
	activated.MakeEmpty();
	expect("unit.allowed.uninstall", active, deactivated, activated, 0, 0);
	fill(activated, sRenga101, kSystem, END);
	expect("unit.allowed.renga_to_renga", active, deactivated, activated, 0,
		0);
	fill(active, sPortsRenga, kSystem, END);
	fill(deactivated, sPortsRenga, kSystem, END);
	expect("unit.allowed.foreign_to_renga", active, deactivated, activated,
		0, 0);
	fill(active, sRenga, kSystem, END);
	deactivated.MakeEmpty();
	fill(activated, sFree, kSystem, END);
	expect("unit.allowed.unrelated_foreign_install", active, deactivated,
		activated, 0, 0);
}


static void
test_system_names()
{
	BStringList names;
	RengaBoundary::ParseSystemPackageNames("# The system packages\n"
		"haiku\n  haiku_loader  \n\nwebpositive # the browser\nhaiku\n",
		names);
	report("unit.names.parse", names.CountStrings() == 3
			&& names.StringAt(0) == "haiku"
			&& names.StringAt(1) == "haiku_loader"
			&& names.StringAt(2) == "webpositive",
		"%" B_PRId32 " names: %s", names.CountStrings(),
		names.Join(",").String());

	// A listed name stays refused with no Renga package of it active.
	PackageList active(10), deactivated(10), activated(10);
	fill(activated, sForeignLoader, kSystem, END);
	expect("unit.names.listed_refused", active, deactivated, activated, 1,
		RengaBoundary::RULE_LISTED_SYSTEM_NAME, &names);
	BStringList others;
	RengaBoundary::ParseSystemPackageNames("haiku\nwebpositive\n", others);
	expect("unit.names.unlisted_allowed", active, deactivated, activated, 0,
		0, &others);
	// With the Renga package of that name replaced, rule 1 names it once.
	BPackageInfo* rengaLoader = make("haiku_loader", "r1~beta5_1-1",
		"Techniix", "The Haiku build system", "\trenga_package = 1",
		"flags system_package");
	fill(active, rengaLoader, kSystem, END);
	fill(deactivated, rengaLoader, kSystem, END);
	expect("unit.names.listed_and_replaced_once", active, deactivated,
		activated, 1, RengaBoundary::RULE_SAME_NAME, &names);
	delete rengaLoader;
}


static void
test_settings()
{
	struct {
		const char* text;
		bool on;
		const char* name;
	} cases[] = {
		{ NULL, true, "missing" },
		{ "guard on\n", true, "on" },
		{ "guard off\n", false, "off" },
		{ "guard OFF\n", false, "off_upper_case" },
		{ "# set by the Repositories preference\nguard off\n", false,
			"off_with_comment" },
		{ "guard maybe\n", true, "unknown_value" },
		{ "}}} garbage {{{", true, "garbage" },
		{ "", true, "empty" },
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		bool on = RengaBoundary::ParseGuardSetting(cases[i].text);
		BString name("unit.settings.");
		name << cases[i].name;
		report(name.String(), on == cases[i].on, "guard %s, want %s",
			on ? "on" : "off", cases[i].on ? "on" : "off");
	}

	// M-4 PR 5 (PR #95 review, finding 8): "keep_restore_points <n>", 0 to
	// 99, anything else the default 3; a corrupt file keeps the switch on
	// and N at 3
	struct {
		const char* text;
		int32 keep;
		bool on;
		const char* name;
	} keepCases[] = {
		{ NULL, 3, true, "missing_file" },
		{ "guard on\nkeep_restore_points 0\n", 0, true, "zero" },
		{ "keep_restore_points 5\n", 5, true, "five" },
		{ "keep_restore_points 99\n", 99, true, "max" },
		{ "keep_restore_points -1\n", 3, true, "negative" },
		{ "keep_restore_points 3x\n", 3, true, "trailing_garbage" },
		{ "keep_restore_points 100\n", 3, true, "too_large" },
		{ "keep_restore_points\n", 3, true, "no_value" },
		{ "guard off\n", 3, false, "key_missing" },
		{ "\x01\x02}}}{{ keep_restore_points ][ guard \xff\n", 3, true,
			"corrupt" },
	};
	for (size_t i = 0; i < sizeof(keepCases) / sizeof(keepCases[0]); i++) {
		int32 keep = RengaBoundary::ParseKeepRestorePoints(keepCases[i].text);
		bool on = RengaBoundary::ParseGuardSetting(keepCases[i].text);
		BString name("unit.settings.keep_");
		name << keepCases[i].name;
		report(name.String(), keep == keepCases[i].keep
				&& on == keepCases[i].on,
			"keep %" B_PRId32 " (want %" B_PRId32 "), guard %s (want %s)",
			keep, keepCases[i].keep, on ? "on" : "off",
			keepCases[i].on ? "on" : "off");
	}
}


static void
test_pairs()
{
	BString renga = sRenga->CanonicalFileName();
	BString ports = sPortsRenga->CanonicalFileName();
	BString pair = RengaBoundary::ConfirmationPair(renga, ports);
	BStringList confirmations;
	confirmations.Add(pair);
	bool pass = pair == "cetestrenga-1-100-any.hpkg -> cetestrenga-2-1-any.hpkg"
		&& RengaBoundary::IsConfirmed(confirmations, renga, ports)
		&& !RengaBoundary::IsConfirmed(confirmations, renga,
			sShadow->CanonicalFileName())
		&& !RengaBoundary::IsConfirmed(confirmations, ports, renga)
		&& !RengaBoundary::IsConfirmed(confirmations, renga, "")
		&& !RengaBoundary::IsConfirmed(BStringList(), renga, ports);
	report("unit.pairs.match", pass, "\"%s\": the exact pair only",
		pair.String());

	// A refusal by the system package list: "system:<name> -> <file>".
	RengaBoundary::Package foreign(sForeignLoader);
	RengaBoundary::Crossing listed(NULL, &foreign,
		RengaBoundary::RULE_LISTED_SYSTEM_NAME);
	BString systemPair = RengaBoundary::ConfirmationPair(listed);
	BStringList systemConfirmations;
	systemConfirmations.Add(systemPair);
	RengaBoundary::Package rengaPackage(sRenga);
	RengaBoundary::Crossing named(&rengaPackage, &foreign,
		RengaBoundary::RULE_SAME_NAME);
	bool systemPass = systemPair == BString("system:haiku_loader -> ")
			<< sForeignLoader->CanonicalFileName()
		&& RengaBoundary::IsConfirmed(systemConfirmations, listed)
		&& !RengaBoundary::IsConfirmed(systemConfirmations, named)
		&& !RengaBoundary::IsConfirmed(confirmations, listed);
	report("unit.pairs.system_name", systemPass,
		"\"%s\" confirms the listed-name refusal only",
		systemPair.String());
}


/*!	package_daemon's backstop (PR 3): CountUnconfirmed() on the crossings
	FindCrossings() gives for a transaction, against its confirmations.
*/
static void
test_daemon_pairs()
{
	PackageList active(4), deactivated(4), activated(4);

	// deactivate 1-100, activate the HaikuPorts 2-1: one crossing
	fill(active, sRenga, kSystem, END);
	fill(deactivated, sRenga, kSystem, END);
	fill(activated, sPortsRenga, kSystem, END);
	CrossingList crossings(4);
	status_t error = RengaBoundary::FindCrossings(active, deactivated,
		activated, NULL, crossings);
	BString renga = sRenga->CanonicalFileName();
	BString ports = sPortsRenga->CanonicalFileName();
	BString exact = RengaBoundary::ConfirmationPair(renga, ports);

	struct {
		const char*	name;
		const char*	pair;
		int32		unconfirmed;
	} cases[] = {
		{ "unit.daemon.no_confirmation", NULL, 1 },
		{ "unit.daemon.wrong_pair",
			"cetestrenga-1-100-any.hpkg -> cetestshadow-1-1-any.hpkg", 1 },
		{ "unit.daemon.reversed_pair",
			"cetestrenga-2-1-any.hpkg -> cetestrenga-1-100-any.hpkg", 1 },
		{ "unit.daemon.renga_name_only", "cetestrenga", 1 },
		{ "unit.daemon.extra_space",
			"cetestrenga-1-100-any.hpkg  -> cetestrenga-2-1-any.hpkg", 1 },
		{ "unit.daemon.exact_pair", exact.String(), 0 },
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		BStringList confirmations;
		if (cases[i].pair != NULL)
			confirmations.Add(cases[i].pair);
		const RengaBoundary::Crossing* first = NULL;
		int32 unconfirmed = RengaBoundary::CountUnconfirmed(confirmations,
			crossings, &first);
		bool pass = error == B_OK && crossings.CountItems() == 1
			&& unconfirmed == cases[i].unconfirmed
			&& (unconfirmed == 0 ? first == NULL
				: first == crossings.ItemAt(0));
		report(cases[i].name, pass, "confirmation \"%s\": %" B_PRId32
			" unconfirmed, want %" B_PRId32 " (%s)",
			cases[i].pair != NULL ? cases[i].pair : "", unconfirmed,
			cases[i].unconfirmed, describe(crossings).String());
	}

	// two crossings, only the first confirmed: the second is the refused one
	RengaBoundary::Package rengaPackage(sRenga);
	RengaBoundary::Package portsPackage(sPortsRenga);
	RengaBoundary::Package shadowPackage(sShadow, kHome);
	CrossingList two(2);
	two.AddItem(new RengaBoundary::Crossing(&rengaPackage, &portsPackage,
		RengaBoundary::RULE_SAME_NAME));
	two.AddItem(new RengaBoundary::Crossing(&rengaPackage, &shadowPackage,
		RengaBoundary::RULE_SHADOW));
	BStringList partial;
	partial.Add(exact);
	const RengaBoundary::Crossing* first = NULL;
	int32 unconfirmed = RengaBoundary::CountUnconfirmed(partial, two, &first);
	report("unit.daemon.partial", unconfirmed == 1 && first == two.ItemAt(1),
		"one of two pairs confirmed: %" B_PRId32 " unconfirmed, the refused "
		"one is %s", unconfirmed, first == two.ItemAt(1) ? "the shadow"
			: "wrong");

	// home: a foreign package in home shadows a Renga package of the
	// system location (the daemon adds the system's packages to R)
	fill(active, sRenga, kSystem, END);
	deactivated.MakeEmpty();
	fill(activated, sPortsRenga, kHome, END);
	CrossingList home(2);
	error = RengaBoundary::FindCrossings(active, deactivated, activated, NULL,
		home);
	BStringList homeConfirmations;
	homeConfirmations.Add(exact);
	bool homePass = error == B_OK && home.CountItems() == 1
		&& home.ItemAt(0)->rule == RengaBoundary::RULE_SHADOW
		&& RengaBoundary::CountUnconfirmed(BStringList(), home) == 1
		&& RengaBoundary::CountUnconfirmed(homeConfirmations, home) == 0;
	report("unit.daemon.home_shadow", homePass, "%s; the exact pair "
		"confirms it", describe(home).String());
}


/*!	The confirmations travel in BActivationTransaction's archive; an
	archive without the field (an old client) means none.
*/
static void
test_transaction_archive()
{
	const char* field = B_ACTIVATION_TRANSACTION_CONFIRMED_REPLACEMENTS_FIELD;
	BString pair = RengaBoundary::ConfirmationPair(
		sRenga->CanonicalFileName(), sPortsRenga->CanonicalFileName());

	BActivationTransaction transaction;
	transaction.SetTo(BPackageKit::B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, 7,
		"transaction-1");
	transaction.AddPackageToActivate(sPortsRenga->CanonicalFileName());
	transaction.AddPackageToDeactivate(sRenga->CanonicalFileName());
	bool added = transaction.AddConfirmedReplacement(pair)
		&& transaction.AddConfirmedReplacement(pair)
		&& !transaction.AddConfirmedReplacement("");
	BMessage archive;
	status_t error = transaction.Archive(&archive);
	status_t readError = B_ERROR;
	BActivationTransaction back(&archive, &readError);
	bool pass = added && error == B_OK && readError == B_OK
		&& back.ConfirmedReplacements().CountStrings() == 1
		&& back.ConfirmedReplacements().StringAt(0) == pair
		&& back.PackagesToActivate().CountStrings() == 1;
	report("unit.transaction.archive", pass, "archive %s, read %s, %" B_PRId32
		" pair(s)", strerror(error), strerror(readError),
		back.ConfirmedReplacements().CountStrings());

	// an old client: the same archive without the field
	BMessage old(archive);
	old.RemoveName(field);
	readError = B_ERROR;
	BActivationTransaction oldBack(&old, &readError);
	BActivationTransaction none;
	none.SetTo(BPackageKit::B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, 7,
		"transaction-1");
	none.AddPackageToActivate(sPortsRenga->CanonicalFileName());
	BMessage noneArchive;
	none.Archive(&noneArchive);
	bool oldPass = readError == B_OK && oldBack.InitCheck() == B_OK
		&& oldBack.ConfirmedReplacements().IsEmpty()
		&& !noneArchive.HasString(field);
	report("unit.transaction.old_client", oldPass, "no field: read %s, %"
		B_PRId32 " pair(s); none to send adds no field: %s",
		strerror(readError), oldBack.ConfirmedReplacements().CountStrings(),
		noneArchive.HasString(field) ? "no" : "yes");
}


static void
test_image()
{
	BPath path;
	find_directory(B_SYSTEM_PACKAGES_DIRECTORY, &path);
	BDirectory directory(path.Path());
	BEntry entry;
	int32 marked = 0;
	BStringList markedNames, builtHere;
	BString unmarked, missing;
	while (directory.GetNextEntry(&entry) == B_OK) {
		BPath file;
		entry.GetPath(&file);
		if (!BString(file.Leaf()).EndsWith(".hpkg"))
			continue;
		BPackageInfo info;
		if (info.ReadFromPackageFile(file.Path()) != B_OK) {
			missing << " " << file.Leaf() << " (unreadable)";
			continue;
		}
		if (info.Packager() == RengaBoundary::kBuildSystemPackager
			&& info.Vendor() == RengaBoundary::kRengaVendor) {
			builtHere.Add(info.Name());
		}
		if (RengaBoundary::HasMarker(info)) {
			marked++;
			markedNames.Add(info.Name());
		} else if (info.Packager() == RengaBoundary::kBuildSystemPackager
			&& info.Vendor() == RengaBoundary::kRengaVendor) {
			// built from this tree's templates: must carry the marker
			missing << " " << info.CanonicalFileName();
		} else if (RengaBoundary::IsRengaByTransitionRule(info)) {
			unmarked << " " << info.CanonicalFileName();
		} else if (info.Vendor() == RengaBoundary::kRengaVendor) {
			// vendor Techniix but not Renga's even by the transition rule:
			// a RengaPorts package from before the marker that the rule
			// does not cover (unprotected until rebuilt with the marker)
			missing << " " << info.CanonicalFileName()
				<< " (vendor Techniix, not covered by the transition rule)";
		}
	}
	report("marker.coverage", marked > 0 && missing.IsEmpty(),
		"%" B_PRId32 " marked; without the marker:%s; Renga (unmarked):%s",
		marked, missing.IsEmpty() ? " none" : missing.String(),
		unmarked.IsEmpty() ? " none" : unmarked.String());

	BStringList names;
	status_t error = RengaBoundary::ReadSystemPackageNames(names);
	BString notMarked, notListed;
	for (int32 i = 0; i < names.CountStrings(); i++) {
		if (!markedNames.HasString(names.StringAt(i)))
			notMarked << " " << names.StringAt(i);
	}
	// Every system package this tree built (vendor Techniix, packager the
	// build system) must be on the list, or a foreign package of its name
	// would not stay hidden after an uninstall.
	for (int32 i = 0; i < builtHere.CountStrings(); i++) {
		if (!names.HasString(builtHere.StringAt(i)))
			notListed << " " << builtHere.StringAt(i);
	}
	report("marker.system_list", error == B_OK && names.HasString("haiku")
			&& names.HasString("haiku_loader") && notMarked.IsEmpty()
			&& notListed.IsEmpty(),
		"%s: %s; not an installed marked package:%s; installed system "
		"package built here but not listed:%s",
		RengaBoundary::kSystemPackageListPath,
		error == B_OK ? names.Join(" ").String() : strerror(error),
		notMarked.IsEmpty() ? " none" : notMarked.String(),
		notListed.IsEmpty() ? " none" : notListed.String());
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	make_fixtures();
	test_identity();
	test_origin();
	test_rules();
	test_system_names();
	test_settings();
	test_pairs();
	test_daemon_pairs();
	test_transaction_archive();
	test_image();

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	fflush(stdout);
	return sFailures == 0 ? 0 : 1;
}

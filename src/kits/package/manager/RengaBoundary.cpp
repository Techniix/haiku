/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include <package/manager/RengaBoundary.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <new>

#include <driver_settings.h>
#include <boot_state.h>
#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <FindDirectory.h>
#include <Path.h>
#include <package/InstallationLocationInfo.h>
#include <package/PackageInfo.h>
#include <package/PackageRoster.h>
#include <package/PackagesDirectoryDefs.h>
#include <package/PackageResolvable.h>
#include <package/PackageResolvableExpression.h>


namespace BPackageKit {

namespace BPrivate {


const char* const RengaBoundary::kMarkerName = "renga_package";
const char* const RengaBoundary::kRengaVendor = "Techniix";
const char* const RengaBoundary::kHaikuVendor = "Haiku Project";
const char* const RengaBoundary::kBuildSystemPackager
	= "The Haiku build system";
const char* const RengaBoundary::kRengaRequirement = "renga";
const char* const RengaBoundary::kHaikuRepositoryPrefix
	= "tag:haiku-os.org,2001:repositories/haiku/";
const char* const RengaBoundary::kHaikuPortsRepositoryPrefix
	= "tag:haikuports.org,2013:repositories/haikuports/";
const char* const RengaBoundary::kRengaRepositoryPrefix
	= "tag:techniix.github.io,2026:RengaPorts/";
const char* const RengaBoundary::kSettingsFileName = "package-boundary";
const char* const RengaBoundary::kSystemNamePrefix = "system:";
const char* const RengaBoundary::kSystemPackageListPath
	= "package-boundary/system-packages";


// The most a settings file or the name list may hold; both are a few lines.
static const off_t kMaxTextFileSize = 64 * 1024;


/*!	The name of a "replaces" entry: the entry up to an operator or a space
	(package infos list names, but a version expression is tolerated).
*/
static BString
entry_name(const BString& entry)
{
	BString name(entry);
	int32 end = name.FindFirst(' ');
	const char* operators = "<>=!";
	for (const char* op = operators; *op != '\0'; op++) {
		int32 at = name.FindFirst(*op);
		if (at >= 0 && (end < 0 || at < end))
			end = at;
	}
	if (end >= 0)
		name.Truncate(end);
	name.Trim();
	return name;
}


static bool
lists_replacement_of(const BPackageInfo& candidate, const BString& name)
{
	const BStringList& replaces = candidate.ReplacesList();
	for (int32 i = 0; i < replaces.CountStrings(); i++) {
		if (entry_name(replaces.StringAt(i)) == name)
			return true;
	}
	return false;
}


/*!	Whether \a version satisfies a conflicts entry's operator and version,
	with the plain operator semantics. BPackageResolvableExpression::Matches()
	is the requires rule: without a compatible version it only accepts an
	exact match, so "conflicts { foo < 2 }" would never match foo 1.
	An entry without a version matches every version; a resolvable without
	a version matches only an entry without one.
*/
static bool
conflict_matches(const BPackageResolvableExpression& conflict,
	const BPackageVersion& version)
{
	if (conflict.Version().InitCheck() != B_OK)
		return true;
	if (version.InitCheck() != B_OK)
		return false;

	int compare = version.Compare(conflict.Version());
	switch (conflict.Operator()) {
		case B_PACKAGE_RESOLVABLE_OP_LESS:
			return compare < 0;
		case B_PACKAGE_RESOLVABLE_OP_LESS_EQUAL:
			return compare <= 0;
		case B_PACKAGE_RESOLVABLE_OP_EQUAL:
			return compare == 0;
		case B_PACKAGE_RESOLVABLE_OP_NOT_EQUAL:
			return compare != 0;
		case B_PACKAGE_RESOLVABLE_OP_GREATER_EQUAL:
			return compare >= 0;
		case B_PACKAGE_RESOLVABLE_OP_GREATER:
			return compare > 0;
		default:
			return false;
	}
}


//! \a info's conflicts name \a other (the package or one of its provides).
static bool
conflicts_with(const BPackageInfo& info, const BPackageInfo& other)
{
	const BObjectList<BPackageResolvableExpression, true>& conflicts
		= info.ConflictsList();
	for (int32 i = 0; i < conflicts.CountItems(); i++) {
		const BPackageResolvableExpression* conflict = conflicts.ItemAt(i);
		if (conflict->Name() == other.Name()
			&& conflict_matches(*conflict, other.Version())) {
			return true;
		}
		const BObjectList<BPackageResolvable, true>& provides
			= other.ProvidesList();
		for (int32 k = 0; k < provides.CountItems(); k++) {
			const BPackageResolvable* resolvable = provides.ItemAt(k);
			if (conflict->Name() == resolvable->Name()
				&& conflict_matches(*conflict, resolvable->Version())) {
				return true;
			}
		}
	}
	return false;
}


/*!	Whether a provided resolvable counts for shadowing (rule 4): libraries,
	commands, development files and package names (no "<type>:" prefix).
	The marker itself never does.
*/
static bool
is_shadowable_resolvable(const BString& name)
{
	if (name == RengaBoundary::kMarkerName)
		return false;
	if (name.StartsWith("lib:") || name.StartsWith("cmd:")
		|| name.StartsWith("devel:")) {
		return true;
	}
	return name.FindFirst(':') < 0;
}


//! \a info provides \a name, counting its own package name.
static bool
provides_name(const BPackageInfo& info, const BString& name)
{
	if (info.Name() == name)
		return true;
	const BObjectList<BPackageResolvable, true>& provides
		= info.ProvidesList();
	for (int32 i = 0; i < provides.CountItems(); i++) {
		if (provides.ItemAt(i)->Name() == name)
			return true;
	}
	return false;
}


/*!	The first resolvable both packages provide that counts for shadowing,
	or "" if there is none.
*/
static BString
shared_resolvable(const BPackageInfo& a, const BPackageInfo& b)
{
	if (is_shadowable_resolvable(a.Name()) && provides_name(b, a.Name()))
		return a.Name();
	const BObjectList<BPackageResolvable, true>& provides = a.ProvidesList();
	for (int32 i = 0; i < provides.CountItems(); i++) {
		const BString& name = provides.ItemAt(i)->Name();
		if (is_shadowable_resolvable(name) && provides_name(b, name))
			return name;
	}
	return BString();
}


static bool
same_package(const RengaBoundary::Package& a,
	const RengaBoundary::Package& b)
{
	if (a.info == b.info)
		return true;
	return a.location == b.location && a.info->Name() == b.info->Name()
		&& a.info->Version() == b.info->Version();
}


static bool
contains_package(const RengaBoundary::PackageList& list,
	const RengaBoundary::Package& package)
{
	for (int32 i = 0; i < list.CountItems(); i++) {
		if (same_package(*list.ItemAt(i), package))
			return true;
	}
	return false;
}


static status_t
add_crossing(RengaBoundary::CrossingList& crossings,
	const RengaBoundary::Package* renga,
	const RengaBoundary::Package* foreign, int32 rule)
{
	for (int32 i = 0; i < crossings.CountItems(); i++) {
		const RengaBoundary::Crossing* crossing = crossings.ItemAt(i);
		if (crossing->renga == renga && crossing->foreign == foreign)
			return B_OK;
	}
	RengaBoundary::Crossing* crossing
		= new(std::nothrow) RengaBoundary::Crossing(renga, foreign, rule);
	if (crossing == NULL || !crossings.AddItem(crossing)) {
		delete crossing;
		return B_NO_MEMORY;
	}
	return B_OK;
}


//! \a renga requires something \a foreign provides (by name).
static bool
is_required_by(const BPackageInfo& foreign, const BPackageInfo& renga)
{
	const BObjectList<BPackageResolvableExpression, true>& requirements
		= renga.RequiresList();
	for (int32 i = 0; i < requirements.CountItems(); i++) {
		if (provides_name(foreign, requirements.ItemAt(i)->Name()))
			return true;
	}
	return false;
}


/*!	Whether \a foreign counts for rule 3 against \a renga: it is tied to
	renga (its name, replaces or conflicts), it provides something renga
	requires, or its name is new, that is no package of that name is active
	in its location. An update of an unrelated foreign package that is
	already active is not a "foreign install"; an update of one that renga
	depends on is (PR 2 review point: a solver that drops renga because a
	foreign dependency changed under it must be stopped, not just one that
	installs something new).
*/
static bool
counts_for_rule3(const RengaBoundary::Package& foreign,
	const RengaBoundary::Package& renga,
	const RengaBoundary::PackageList& active)
{
	if (foreign.info->Name() == renga.info->Name()
		|| RengaBoundary::ReplacesUnderOtherName(*foreign.info, *renga.info)
		|| is_required_by(*foreign.info, *renga.info)) {
		return true;
	}
	for (int32 i = 0; i < active.CountItems(); i++) {
		const RengaBoundary::Package* package = active.ItemAt(i);
		if (package->location == foreign.location
			&& package->info->Name() == foreign.info->Name()) {
			return false;
		}
	}
	return true;
}


static bool
has_crossing_for(const RengaBoundary::CrossingList& crossings,
	const RengaBoundary::Package* renga)
{
	for (int32 i = 0; i < crossings.CountItems(); i++) {
		if (crossings.ItemAt(i)->renga == renga)
			return true;
	}
	return false;
}


static bool
is_foreign_of_crossing(const RengaBoundary::CrossingList& crossings,
	const RengaBoundary::Package* foreign, int32 rule)
{
	for (int32 i = 0; i < crossings.CountItems(); i++) {
		const RengaBoundary::Crossing* crossing = crossings.ItemAt(i);
		if (crossing->foreign == foreign && crossing->rule == rule)
			return true;
	}
	return false;
}


static status_t
read_text_file(const BPath& path, BString& _text)
{
	BFile file;
	status_t error = file.SetTo(path.Path(), B_READ_ONLY);
	if (error != B_OK)
		return error;
	off_t size;
	error = file.GetSize(&size);
	if (error != B_OK)
		return error;
	if (size > kMaxTextFileSize)
		return B_BAD_DATA;

	char* buffer = _text.LockBuffer(size + 1);
	if (buffer == NULL)
		return B_NO_MEMORY;
	ssize_t bytesRead = file.ReadAt(0, buffer, size);
	if (bytesRead < 0) {
		_text.UnlockBuffer(0);
		return bytesRead;
	}
	buffer[bytesRead] = '\0';
	_text.UnlockBuffer(bytesRead);
	return B_OK;
}


// #pragma mark - identity


/*static*/ bool
RengaBoundary::HasMarker(const BPackageInfo& info)
{
	const BObjectList<BPackageResolvable, true>& provides
		= info.ProvidesList();
	for (int32 i = 0; i < provides.CountItems(); i++) {
		if (provides.ItemAt(i)->Name() == kMarkerName)
			return true;
	}
	return false;
}


/*static*/ bool
RengaBoundary::IsRengaByTransitionRule(const BPackageInfo& info)
{
	if (HasMarker(info) || info.Vendor() != kRengaVendor)
		return false;

	if ((info.Flags() & B_PACKAGE_FLAG_SYSTEM_PACKAGE) != 0)
		return true;
	if (info.Packager() == kBuildSystemPackager)
		return true;

	const BObjectList<BPackageResolvableExpression, true>& requirements
		= info.RequiresList();
	for (int32 i = 0; i < requirements.CountItems(); i++) {
		if (requirements.ItemAt(i)->Name() == kRengaRequirement)
			return true;
	}
	return false;
}


/*static*/ bool
RengaBoundary::IsRengaPackage(const BPackageInfo& info)
{
	return HasMarker(info) || IsRengaByTransitionRule(info);
}


/*static*/ BString
RengaBoundary::Origin(const BPackageInfo& info,
	const BString& repositoryIdentifier, bool isLocalFile)
{
	if (HasMarker(info))
		return "Renga";
	if (IsRengaByTransitionRule(info))
		return "Renga (unmarked)";

	if (!isLocalFile) {
		if (repositoryIdentifier.StartsWith(kHaikuRepositoryPrefix))
			return "Haiku";
		if (repositoryIdentifier.StartsWith(kHaikuPortsRepositoryPrefix))
			return "HaikuPorts";
		if (repositoryIdentifier.IsEmpty() && info.Vendor() == kHaikuVendor) {
			// installed: no repository to tell
			return info.Packager() == kBuildSystemPackager
				? "Haiku" : "HaikuPorts";
		}
	}

	BString label("other (");
	if (isLocalFile)
		label << "local file";
	else if (info.Vendor().IsEmpty())
		label << "no vendor";
	else
		label << info.Vendor();
	label << ")";
	return label;
}


// #pragma mark - crossings


/*static*/ bool
RengaBoundary::TakesPlaceOf(const BPackageInfo& candidate,
	const BPackageInfo& renga)
{
	if (!IsRengaPackage(candidate))
		return false;
	return candidate.Name() == renga.Name()
		|| lists_replacement_of(candidate, renga.Name());
}


/*static*/ bool
RengaBoundary::ReplacesUnderOtherName(const BPackageInfo& foreign,
	const BPackageInfo& renga)
{
	return lists_replacement_of(foreign, renga.Name())
		|| conflicts_with(foreign, renga) || conflicts_with(renga, foreign);
}


/*static*/ bool
RengaBoundary::IsSearchedBeforeOrAt(int32 location, int32 otherLocation)
{
	if (location == otherLocation)
		return true;
	return location == LOCATION_HOME && otherLocation == LOCATION_SYSTEM;
}


/*static*/ bool
RengaBoundary::IsShadow(const Package& foreign, const Package& renga,
	const PackageList& deactivated)
{
	if (IsRengaPackage(*foreign.info) || !IsRengaPackage(*renga.info))
		return false;
	if (!IsSearchedBeforeOrAt(foreign.location, renga.location))
		return false;

	// Same location: packagefs gives a file to a system package over a
	// non-system one, whatever the versions.
	if (foreign.location == renga.location
		&& (renga.info->Flags() & B_PACKAGE_FLAG_SYSTEM_PACKAGE) != 0) {
		return false;
	}

	BString shared = shared_resolvable(*foreign.info, *renga.info);
	if (shared.IsEmpty())
		return false;

	// An existing neighbour: a package of the foreign package's name that
	// is deactivated and provided the same resolvable (an update of a
	// package that already coexisted with the Renga one).
	for (int32 i = 0; i < deactivated.CountItems(); i++) {
		const Package* old = deactivated.ItemAt(i);
		if (old->info->Name() == foreign.info->Name()
			&& old->location == foreign.location
			&& provides_name(*old->info, shared)) {
			return false;
		}
	}
	return true;
}


/*static*/ status_t
RengaBoundary::FindCrossings(const PackageList& active,
	const PackageList& deactivated, const PackageList& activated,
	const BStringList* systemPackageNames, CrossingList& _crossings)
{
	// Replacement: rules 1 to 3, for each Renga package deactivated.
	for (int32 i = 0; i < deactivated.CountItems(); i++) {
		const Package* renga = deactivated.ItemAt(i);
		if (!IsRengaPackage(*renga->info))
			continue;

		bool takenPlace = false;
		for (int32 k = 0; k < activated.CountItems(); k++) {
			const Package* candidate = activated.ItemAt(k);
			const BPackageInfo& info = *candidate->info;
			if (TakesPlaceOf(info, *renga->info)) {
				takenPlace = true;
				continue;
			}
			if (IsRengaPackage(info))
				continue;

			status_t error = B_OK;
			if (info.Name() == renga->info->Name()) {
				error = add_crossing(_crossings, renga, candidate,
					RULE_SAME_NAME);
			} else if (ReplacesUnderOtherName(info, *renga->info)) {
				error = add_crossing(_crossings, renga, candidate,
					RULE_REPLACED_UNDER_OTHER_NAME);
			}
			if (error != B_OK)
				return error;
		}

		// Rule 3: removed because of a foreign install. Only when rules 1
		// and 2 did not already name it; one pair per foreign package that
		// counts (counts_for_rule3()).
		if (takenPlace || has_crossing_for(_crossings, renga))
			continue;
		for (int32 k = 0; k < activated.CountItems(); k++) {
			const Package* candidate = activated.ItemAt(k);
			if (IsRengaPackage(*candidate->info)
				|| !counts_for_rule3(*candidate, *renga, active)) {
				continue;
			}
			status_t error = add_crossing(_crossings, renga, candidate,
				RULE_REMOVED_BY_FOREIGN_INSTALL);
			if (error != B_OK)
				return error;
		}
	}

	// Shadowing: rule 4, against the Renga packages active afterwards: the
	// active ones not deactivated (pass 0), and the Renga ones activated
	// (pass 1). Two passes instead of a merged list, so that no list
	// template is instantiated (and exported) here.
	for (int32 k = 0; k < activated.CountItems(); k++) {
		const Package* foreign = activated.ItemAt(k);
		if (IsRengaPackage(*foreign->info))
			continue;
		for (int32 pass = 0; pass < 2; pass++) {
			const PackageList& list = pass == 0 ? active : activated;
			for (int32 i = 0; i < list.CountItems(); i++) {
				const Package* renga = list.ItemAt(i);
				if (!IsRengaPackage(*renga->info)
					|| (pass == 0 && contains_package(deactivated, *renga))
					|| !IsShadow(*foreign, *renga, deactivated)) {
					continue;
				}
				status_t error = add_crossing(_crossings, renga, foreign,
					RULE_SHADOW);
				if (error != B_OK)
					return error;
			}
		}
	}

	// A foreign package with the name of a system package the image ships,
	// with no Renga package of that name being replaced (rule 1 names
	// those).
	if (systemPackageNames != NULL) {
		for (int32 k = 0; k < activated.CountItems(); k++) {
			const Package* foreign = activated.ItemAt(k);
			if (IsRengaPackage(*foreign->info)
				|| !IsSystemPackageName(*systemPackageNames,
					foreign->info->Name())
				|| is_foreign_of_crossing(_crossings, foreign,
					RULE_SAME_NAME)) {
				continue;
			}
			status_t error = add_crossing(_crossings, NULL, foreign,
				RULE_LISTED_SYSTEM_NAME);
			if (error != B_OK)
				return error;
		}
	}

	return B_OK;
}


// #pragma mark - system package names


/*static*/ void
RengaBoundary::ParseSystemPackageNames(const char* text, BStringList& _names)
{
	_names.MakeEmpty();
	if (text == NULL)
		return;

	BString all(text);
	BStringList lines;
	all.Split("\n", false, lines);
	for (int32 i = 0; i < lines.CountStrings(); i++) {
		BString line = lines.StringAt(i);
		int32 comment = line.FindFirst('#');
		if (comment >= 0)
			line.Truncate(comment);
		line.Trim();
		if (line.IsEmpty() || _names.HasString(line))
			continue;
		_names.Add(line);
	}
}


/*static*/ status_t
RengaBoundary::ReadSystemPackageNames(BStringList& _names)
{
	_names.MakeEmpty();
	BPath path;
	status_t error = find_directory(B_SYSTEM_DATA_DIRECTORY, &path);
	if (error == B_OK)
		error = path.Append(kSystemPackageListPath);
	BString text;
	if (error == B_OK)
		error = read_text_file(path, text);
	if (error != B_OK)
		return error;
	ParseSystemPackageNames(text.String(), _names);
	return B_OK;
}


/*static*/ bool
RengaBoundary::IsSystemPackageName(const BStringList& names,
	const BString& name)
{
	return !name.IsEmpty() && names.HasString(name);
}


// #pragma mark - the switch


/*static*/ bool
RengaBoundary::ParseGuardSetting(const char* text)
{
	if (text == NULL)
		return true;

	void* handle = parse_driver_settings_string(text);
	if (handle == NULL)
		return true;
	const char* value = get_driver_parameter(handle, "guard", NULL, NULL);
	bool on = value == NULL || strcasecmp(value, "off") != 0;
	unload_driver_settings(handle);
	return on;
}


/*static*/ bool
RengaBoundary::IsGuardEnabled()
{
	BPath path;
	if (find_directory(B_SYSTEM_SETTINGS_DIRECTORY, &path) != B_OK
		|| path.Append(kSettingsFileName) != B_OK) {
		return true;
	}
	BString text;
	if (read_text_file(path, text) != B_OK)
		return true;
	return ParseGuardSetting(text.String());
}


/*static*/ int32
RengaBoundary::ParseKeepRestorePoints(const char* text)
{
	if (text == NULL)
		return kDefaultKeepRestorePoints;

	void* handle = parse_driver_settings_string(text);
	if (handle == NULL)
		return kDefaultKeepRestorePoints;
	const char* value = get_driver_parameter(handle, "keep_restore_points",
		NULL, NULL);
	int32 keep = kDefaultKeepRestorePoints;
	if (value != NULL && value[0] >= '0' && value[0] <= '9') {
		char* end;
		long number = strtol(value, &end, 10);
		if (*end == '\0' && number >= 0 && number <= kMaxKeepRestorePoints)
			keep = (int32)number;
	}
	unload_driver_settings(handle);
	return keep;
}


/*static*/ int32
RengaBoundary::KeepRestorePoints()
{
	BPath path;
	if (find_directory(B_SYSTEM_SETTINGS_DIRECTORY, &path) != B_OK
		|| path.Append(kSettingsFileName) != B_OK) {
		return kDefaultKeepRestorePoints;
	}
	BString text;
	if (read_text_file(path, text) != B_OK)
		return kDefaultKeepRestorePoints;
	return ParseKeepRestorePoints(text.String());
}


/*static*/ status_t
RengaBoundary::WriteSettings(bool guardEnabled, int32 keepRestorePoints)
{
	if (keepRestorePoints < 0 || keepRestorePoints > kMaxKeepRestorePoints)
		keepRestorePoints = kDefaultKeepRestorePoints;

	BPath path;
	status_t error = find_directory(B_SYSTEM_SETTINGS_DIRECTORY, &path);
	if (error != B_OK || (error = path.Append(kSettingsFileName)) != B_OK)
		return error;

	BString text;
	text << "# Renga package boundary (docs/design/renga-package-boundary.md, "
		"section 5)\n"
		"guard " << (guardEnabled ? "on" : "off") << "\n"
		"keep_restore_points " << keepRestorePoints << "\n";

	// a temporary file of its own beside the settings file (PR #95 review:
	// two writers never share one)
	BString temporary(path.Path());
	temporary << ".XXXXXX";
	char* temporaryPath = temporary.LockBuffer(0);
	int fd = mkstemp(temporaryPath);
	temporary.UnlockBuffer();
	if (fd < 0)
		return errno;
	ssize_t written = write(fd, text.String(), text.Length());
	if (written != text.Length())
		error = written < 0 ? errno : B_IO_ERROR;
	if (error == B_OK && fsync(fd) != 0)
		error = errno;
	close(fd);
	if (error == B_OK && rename(temporary.String(), path.Path()) != 0)
		error = errno;
	if (error != B_OK)
		unlink(temporary.String());
	return error;
}


/*static*/ status_t
RengaBoundary::WriteGuardSetting(bool guardEnabled)
{
	return WriteSettings(guardEnabled, KeepRestorePoints());
}


/*static*/ status_t
RengaBoundary::WriteKeepRestorePoints(int32 keepRestorePoints)
{
	return WriteSettings(IsGuardEnabled(), keepRestorePoints);
}


/*static*/ bool
RengaBoundary::DescribeRestorePoint(BPackageInstallationLocation location,
	const BString& stateName, BString& _label, BString& _statePath)
{
	if (stateName.IsEmpty())
		return false;
	BInstallationLocationInfo info;
	if (BPackageRoster().GetInstallationLocationInfo(location, info) != B_OK)
		return false;
	BDirectory packagesDirectory(&info.PackagesDirectoryRef());
	BPath statePath(&packagesDirectory, PACKAGES_DIRECTORY_ADMIN_DIRECTORY);
	if (statePath.InitCheck() != B_OK || statePath.Append(stateName) != B_OK)
		return false;
	BPath notePath(statePath);
	if (notePath.Append(BootState::kRestorePointFile) != B_OK)
		return false;
	BFile noteFile(notePath.Path(), B_READ_ONLY);
	if (noteFile.InitCheck() != B_OK)
		return false;
	char note[BootState::kRestorePointNoteSize];
	ssize_t bytes = noteFile.Read(note, sizeof(note) - 1);
	note[bytes > 0 ? bytes : 0] = '\0';
	if (!BootState::is_renga_replacement(note))
		return false;

	char label[160];
	if (!BootState::format_state_label(stateName.String(), note, label,
			sizeof(label))) {
		strlcpy(label, stateName.String(), sizeof(label));
	}
	_label = label;
	_statePath = statePath.Path();
	return true;
}


// #pragma mark - confirmations


/*static*/ BString
RengaBoundary::ConfirmationPair(const BString& rengaFile,
	const BString& foreignFile)
{
	BString pair(rengaFile);
	pair << " -> " << foreignFile;
	return pair;
}


/*static*/ BString
RengaBoundary::SystemNameConfirmationPair(const BString& systemPackageName,
	const BString& foreignFile)
{
	BString renga(kSystemNamePrefix);
	renga << systemPackageName;
	return ConfirmationPair(renga, foreignFile);
}


/*static*/ BString
RengaBoundary::ConfirmationPair(const Crossing& crossing)
{
	BString foreign = crossing.foreign->info->CanonicalFileName();
	if (crossing.renga == NULL) {
		return SystemNameConfirmationPair(crossing.foreign->info->Name(),
			foreign);
	}
	return ConfirmationPair(crossing.renga->info->CanonicalFileName(),
		foreign);
}


/*static*/ bool
RengaBoundary::IsConfirmed(const BStringList& confirmations,
	const Crossing& crossing)
{
	return confirmations.HasString(ConfirmationPair(crossing));
}


/*static*/ bool
RengaBoundary::IsConfirmed(const BStringList& confirmations,
	const BString& rengaFile, const BString& foreignFile)
{
	if (rengaFile.IsEmpty() || foreignFile.IsEmpty())
		return false;
	return confirmations.HasString(ConfirmationPair(rengaFile, foreignFile));
}


/*static*/ int32
RengaBoundary::CountUnconfirmed(const BStringList& confirmations,
	const CrossingList& crossings, const Crossing** _firstUnconfirmed)
{
	int32 count = 0;
	if (_firstUnconfirmed != NULL)
		*_firstUnconfirmed = NULL;
	for (int32 i = 0; const Crossing* crossing = crossings.ItemAt(i); i++) {
		if (IsConfirmed(confirmations, *crossing))
			continue;
		if (count == 0 && _firstUnconfirmed != NULL)
			*_firstUnconfirmed = crossing;
		count++;
	}
	return count;
}


}	// namespace BPrivate

}	// namespace BPackageKit

/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _PACKAGE__MANAGER__PRIVATE__RENGA_BOUNDARY_H_
#define _PACKAGE__MANAGER__PRIVATE__RENGA_BOUNDARY_H_


/*!	The Renga package boundary (M-4, docs/design/renga-package-boundary.md):
	what a Renga package is, where a package comes from, and which changes
	of a transaction would let a package from another source replace or
	shadow one. Pure functions over BPackageInfo values: nothing here
	solves, reads a repository or touches a volume, except the two readers
	of the system's settings file and the image's list of system package
	names. libpackage (BPackageManager) and package_daemon use the same
	functions, so both layers apply one rule.
*/


#include <ObjectList.h>
#include <String.h>
#include <StringList.h>
#include <package/PackageDefs.h>


namespace BPackageKit {


class BPackageInfo;


namespace BPrivate {


class RengaBoundary {
public:
	// Installation locations, as far as the boundary is concerned. Home is
	// searched before system (data/system/boot/SetupEnvironment puts
	// $HOME/config/lib and bin first).
	enum {
		LOCATION_SYSTEM	= 0,
		LOCATION_HOME	= 1
	};

	// Why a change is a crossing (note, section 2).
	enum {
		RULE_SAME_NAME					= 1,
			// A has a non-Renga package with r's name.
		RULE_REPLACED_UNDER_OTHER_NAME	= 2,
			// A has a non-Renga f that replaces r, or f and r conflict.
		RULE_REMOVED_BY_FOREIGN_INSTALL	= 3,
			// A has a non-Renga package, and nothing in A takes r's place.
		RULE_SHADOW						= 4,
			// A non-Renga f in A provides what an active Renga r provides,
			// in r's location or one searched before it.
		RULE_LISTED_SYSTEM_NAME			= 5
			// A non-Renga f in A has the name of a system package the
			// image ships (the image's list), with no Renga package of
			// that name deactivated; Renga is NULL, the confirmation pair
			// is "system:<name> -> <foreign file>".
	};

	struct Package {
								Package(const BPackageInfo* info,
									int32 location = LOCATION_SYSTEM)
									:
									info(info),
									location(location)
								{
								}

			const BPackageInfo*	info;
			int32				location;
	};

	typedef BObjectList<Package, true> PackageList;

	struct Crossing {
								Crossing(const Package* renga,
									const Package* foreign, int32 rule)
									:
									renga(renga),
									foreign(foreign),
									rule(rule)
								{
								}

			const Package*		renga;
				// NULL for RULE_LISTED_SYSTEM_NAME
			const Package*		foreign;
			int32				rule;
	};

	typedef BObjectList<Crossing, true> CrossingList;

	// The marker resolvable and the names the rules compare.
	static	const char* const	kMarkerName;
									// "renga_package"
	static	const char* const	kRengaVendor;
									// "Techniix"
	static	const char* const	kHaikuVendor;
									// "Haiku Project"
	static	const char* const	kBuildSystemPackager;
									// "The Haiku build system"
	static	const char* const	kRengaRequirement;
									// "renga"
	static	const char* const	kHaikuRepositoryPrefix;
	static	const char* const	kHaikuPortsRepositoryPrefix;
	static	const char* const	kRengaRepositoryPrefix;
	static	const char* const	kSettingsFileName;
									// in B_SYSTEM_SETTINGS_DIRECTORY
	static	const char* const	kSystemPackageListPath;
									// in B_SYSTEM_DATA_DIRECTORY
	static	const char* const	kSystemNamePrefix;
									// "system:", the Renga side of a
									// RULE_LISTED_SYSTEM_NAME pair

	// Identity (section 1)
	static	bool				HasMarker(const BPackageInfo& info);
	static	bool				IsRengaByTransitionRule(
									const BPackageInfo& info);
									// without the marker: vendor exactly
									// Techniix, and the system_package
									// flag, or the build system as
									// packager, or a requirement of renga
	static	bool				IsRengaPackage(const BPackageInfo& info);

	// Origin labels (section 4): "Renga", "Renga (unmarked)", "Haiku",
	// "HaikuPorts", "other (<vendor>)" or "other (local file)". An empty
	// identifier means an installed package (no repository) unless
	// isLocalFile is set.
	static	BString				Origin(const BPackageInfo& info,
									const BString& repositoryIdentifier,
									bool isLocalFile = false);

	// Crossings (section 2), the building blocks and the whole rule.
	static	bool				TakesPlaceOf(const BPackageInfo& candidate,
									const BPackageInfo& renga);
									// a Renga package with renga's name,
									// or one that lists it in replaces
	static	bool				ReplacesUnderOtherName(
									const BPackageInfo& foreign,
									const BPackageInfo& renga);
									// foreign replaces renga, or either
									// conflicts with the other
	static	bool				IsSearchedBeforeOrAt(int32 location,
									int32 otherLocation);
	static	bool				IsShadow(const Package& foreign,
									const Package& renga,
									const PackageList& deactivated);
	static	status_t			FindCrossings(const PackageList& active,
									const PackageList& deactivated,
									const PackageList& activated,
									const BStringList* systemPackageNames,
									CrossingList& _crossings);
									// active: all packages active in the
									// system and home locations before the
									// transaction (rule 3 reads the
									// foreign ones' names, the rest only
									// the Renga ones)

	// The image's list of system package names (section 2, "Two deliberate
	// transactions"): one name per line, "#" starts a comment.
	static	void				ParseSystemPackageNames(const char* text,
									BStringList& _names);
	static	status_t			ReadSystemPackageNames(BStringList& _names);
	static	bool				IsSystemPackageName(const BStringList& names,
									const BString& name);

	// The switch (section 5): driver_settings, "guard on|off". Missing
	// (NULL), unreadable or anything but "off" means on.
	static	bool				ParseGuardSetting(const char* text);
	static	bool				IsGuardEnabled();

	// PR 5: "keep_restore_points <n>" in the same file, how many restore
	// points made before replacing Renga packages the automatic clean-up
	// keeps (the newest; older ones are removed). Missing or not a number
	// from 0 to kMaxKeepRestorePoints means kDefaultKeepRestorePoints.
	static	const int32			kDefaultKeepRestorePoints = 3;
	static	const int32			kMaxKeepRestorePoints = 99;
	static	int32				ParseKeepRestorePoints(const char* text);
	static	int32				KeepRestorePoints();
	// Writes both keys (a unique temporary file beside it, synced, then
	// renamed over it).
	static	status_t			WriteSettings(bool guardEnabled,
									int32 keepRestorePoints);
	// Change one key: the file is read again just before it is written, so
	// the other key stays as it is (the Repositories preference and Renga
	// Depot write the switch, Control Panel the number).
	static	status_t			WriteGuardSetting(bool guardEnabled);
	static	status_t			WriteKeepRestorePoints(
									int32 keepRestorePoints);

	// PR 4/5: whether the old state stateName of location was saved before
	// Renga packages were replaced (its note's reason line), with its label
	// ("Before replacing Renga packages, <date>") and its directory's path:
	// what pkgman prints and Renga Depot shows after such a transaction.
	static	bool				DescribeRestorePoint(
									BPackageInstallationLocation location,
									const BString& stateName,
									BString& _label, BString& _statePath);

	// Confirmations (section 2, layer 2): "<renga file> -> <foreign file>",
	// and "system:<name> -> <foreign file>" for RULE_LISTED_SYSTEM_NAME.
	static	BString				ConfirmationPair(const BString& rengaFile,
									const BString& foreignFile);
	static	BString				SystemNameConfirmationPair(
									const BString& systemPackageName,
									const BString& foreignFile);
	static	BString				ConfirmationPair(const Crossing& crossing);
	static	bool				IsConfirmed(const BStringList& confirmations,
									const BString& rengaFile,
									const BString& foreignFile);
	static	bool				IsConfirmed(const BStringList& confirmations,
									const Crossing& crossing);
	static	int32				CountUnconfirmed(
									const BStringList& confirmations,
									const CrossingList& crossings,
									const Crossing** _firstUnconfirmed
										= NULL);
									// package_daemon's backstop (section 2,
									// layer 2): the crossings whose exact
									// pair is not in confirmations, and
									// the first of them
};


}	// namespace BPrivate

}	// namespace BPackageKit


#endif	// _PACKAGE__MANAGER__PRIVATE__RENGA_BOUNDARY_H_

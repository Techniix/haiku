/*
 * Copyright 2013-2020, Haiku, Inc. All Rights Reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Ingo Weinhold <ingo_weinhold@gmx.de>
 *		Rene Gollent <rene@gollent.com>
 */


#include <package/manager/PackageManager.h>

#include <glob.h>
#include <unistd.h>
#include <stdlib.h>
#include <errno.h>

#include <set>
#include <vector>

#include <Catalog.h>
#include <driver_settings.h>
#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <FindDirectory.h>
#include <Path.h>
#include <package/CommitTransactionResult.h>
#include <package/DownloadFileRequest.h>
#include <package/PackageInfoSet.h>
#include <package/PackageRoster.h>
#include <package/RefreshRepositoryRequest.h>
#include <package/RepositoryCache.h>
#include <package/solver/SolverPackage.h>
#include <package/solver/SolverPackageSpecifier.h>
#include <package/solver/SolverPackageSpecifierList.h>
#include <package/solver/SolverProblem.h>
#include <package/solver/SolverProblemSolution.h>
#include <package/solver/SolverResult.h>

#include <CopyEngine.h>
#include <package/ActivationTransaction.h>
#include <package/DaemonClient.h>
#include <package/manager/RengaBoundary.h>
#include <package/PackagesDirectoryDefs.h>
#include <package/manager/RepositoryBuilder.h>
#include <package/solver/SolverKeepInstalled.h>

#include "FetchFileJob.h"
#include "FetchUtils.h"
#include "PackageManagerUtils.h"
#include "ValidateChecksumJob.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "PackageManagerKit"


using BPackageKit::BPrivate::FetchUtils;
using BPackageKit::BPrivate::FetchFileJob;
using BPackageKit::BPrivate::ValidateChecksumJob;
using BPackageKit::BPrivate::RengaBoundary;


namespace BPackageKit {

namespace BManager {

namespace BPrivate {


// #pragma mark - Renga package boundary state


/*!	What the Renga package boundary (M-4) keeps for one BPackageManager:
	the switch, the image's list of system package names, the override,
	the installed packages of both locations as they were before the
	transaction (copies, with an index of the Renga packages' names,
	provides and conflicts), the hidden candidates and the crossings of the
	last plan.
*/
struct BPackageManager::RengaBoundaryState {
	typedef std::multimap<BString, int32> Index;

								RengaBoundaryState()
									:
									initialized(false),
									guardEnabled(true),
									activeInfos(20),
									active(20),
									hiddenOwned(10),
									hidden(10),
									crossingsOwned(10),
									crossings(10),
									specifiers(NULL),
									updateMode(false)
								{
								}

			bool				initialized;
			bool				guardEnabled;
			BStringList			systemNames;
			BStringList			overrideNames;
			BObjectList<BPackageInfo, true> activeInfos;
			RengaBoundary::PackageList active;
			Index				rengaIndex;
									// Renga packages' names and provides,
									// and the names their conflicts list
			BObjectList<HiddenForeignCandidate, true> hiddenOwned;
			HiddenForeignCandidateList hidden;
			BObjectList<RengaCrossing, true> crossingsOwned;
			RengaCrossingList	crossings;
			const BSolverPackageSpecifierList* specifiers;
			bool				updateMode;
};


static int32
boundary_location(BPackageInstallationLocation location)
{
	return location == B_PACKAGE_INSTALLATION_LOCATION_HOME
		? RengaBoundary::LOCATION_HOME : RengaBoundary::LOCATION_SYSTEM;
}


static const char*
location_name(int32 location)
{
	return location == RengaBoundary::LOCATION_HOME ? "home" : "system";
}


//! \a info provides \a name, counting its own package name.
static bool
package_provides(const BPackageInfo& info, const BString& name)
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


//! The name a "replaces" or "conflicts" entry names.
static BString
entry_name(const BString& entry)
{
	BPackageResolvableExpression expression(entry);
	if (expression.InitCheck() == B_OK)
		return expression.Name();
	BString name(entry);
	name.Trim();
	return name;
}


/*!	Whether \a version satisfies \a expression's operator and version, with
	the plain operator semantics the solver applies to a select string
	("libsdl2>=2.34" takes 2.34.0-1). BPackageResolvableExpression::
	Matches() is the requires rule, which without a compatible version
	accepts only an exact match.
*/
static bool
version_matches(const BPackageResolvableExpression& expression,
	const BPackageVersion& version)
{
	if (expression.Version().InitCheck() != B_OK)
		return true;
	if (version.InitCheck() != B_OK)
		return false;
	int compare = version.Compare(expression.Version());
	switch (expression.Operator()) {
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


// Names of the packages that were installed only to satisfy the dependencies
// of other packages, one per line, in the administrative directory of the
// installation location. Packages not listed count as explicitly installed.
static const char* const kAutoInstalledPackagesFileName
	= "auto_installed_packages";

// Names of the packages held at the version installed, in the same way. What
// the repositories have of them is left out, so that nothing replaces them.
static const char* const kHeldPackagesFileName = "held_packages";


static status_t
get_administrative_file_path(BPackageInstallationLocation location,
	const char* fileName, BPath& _path)
{
	directory_which packagesWhich;
	switch (location) {
		case B_PACKAGE_INSTALLATION_LOCATION_SYSTEM:
			packagesWhich = B_SYSTEM_PACKAGES_DIRECTORY;
			break;
		case B_PACKAGE_INSTALLATION_LOCATION_HOME:
			packagesWhich = B_USER_PACKAGES_DIRECTORY;
			break;
		default:
			return B_BAD_VALUE;
	}

	status_t error = find_directory(packagesWhich, &_path);
	if (error == B_OK)
		error = _path.Append(PACKAGES_DIRECTORY_ADMIN_DIRECTORY);
	if (error == B_OK)
		error = _path.Append(fileName);
	return error;
}



//!	The installed package of \a repository called \a name, or NULL (from
//	RenkuOS ebb7569cdf, #354, which the hold commands use).
static BSolverPackage*
installed_package_named(BSolverRepository& repository, const BString& name)
{
	for (int32 i = 0; BSolverPackage* package = repository.PackageAt(i); i++) {
		if (package->Info().Name() == name)
			return package;
	}
	return NULL;
}

static void
get_package_names(const BSolverRepository& repository, BStringList& _names)
{
	int32 count = repository.CountPackages();
	for (int32 i = 0; i < count; i++) {
		if (!_names.Add(repository.PackageAt(i)->Name()))
			throw std::bad_alloc();
	}
}


// Compares like the solver does: a required version without a revision stands
// for all revisions of that version (e.g. "foo == 1.2" matches "foo 1.2-3").
static int
compare_to_required(const BPackageVersion& version,
	const BPackageVersion& required)
{
	if (required.Revision() != 0 || version.Revision() == 0)
		return version.Compare(required);

	return BPackageVersion(version.Major(), version.Minor(), version.Micro(),
		version.PreRelease(), 0).Compare(required);
}


// Returns whether a resolvable of the given version, which is compatible back
// to compatibleVersion (if set), might satisfy the given expression. Errs on
// the side of a match.
static bool
might_satisfy(const BPackageResolvableExpression& expression,
	const BPackageVersion& version, const BPackageVersion& compatibleVersion)
{
	const BPackageVersion& required = expression.Version();
	if (required.InitCheck() != B_OK || version.InitCheck() != B_OK)
		return true;

	// Like for the solver, a minimum version is only satisfied by a version
	// that is still compatible with it (e.g. "lib:libavcodec >= 60.31" isn't
	// satisfied by libavcodec 62.28, compatible >= 62).
	bool hasCompatible = compatibleVersion.InitCheck() == B_OK;
	const BPackageVersion& lowest = hasCompatible ? compatibleVersion : version;
	switch (expression.Operator()) {
		case B_PACKAGE_RESOLVABLE_OP_LESS:
			return compare_to_required(lowest, required) < 0;
		case B_PACKAGE_RESOLVABLE_OP_LESS_EQUAL:
			return compare_to_required(lowest, required) <= 0;
		case B_PACKAGE_RESOLVABLE_OP_EQUAL:
			return compare_to_required(lowest, required) <= 0
				&& compare_to_required(version, required) >= 0;
		case B_PACKAGE_RESOLVABLE_OP_GREATER_EQUAL:
			return compare_to_required(version, required) >= 0
				&& (!hasCompatible
					|| compare_to_required(compatibleVersion, required) <= 0);
		case B_PACKAGE_RESOLVABLE_OP_GREATER:
			return compare_to_required(version, required) > 0
				&& (!hasCompatible
					|| compare_to_required(compatibleVersion, required) <= 0);
		default:
			return true;
	}
}


//! Whether a requested specifier (a select string) asks for \a info.
static bool
specifier_matches(const BSolverPackageSpecifier& specifier,
	const BPackageInfo& info)
{
	if (specifier.Type() != BSolverPackageSpecifier::B_SELECT_STRING)
		return false;
	const BString& select = specifier.SelectString();
	BPackageResolvableExpression expression(select);
	if (expression.InitCheck() != B_OK)
		return select == info.Name();
	if (expression.Name() == info.Name())
		return version_matches(expression, info.Version());
	const BObjectList<BPackageResolvable, true>& provides
		= info.ProvidesList();
	for (int32 i = 0; i < provides.CountItems(); i++) {
		const BPackageResolvable* resolvable = provides.ItemAt(i);
		if (resolvable->Name() == expression.Name()
			&& version_matches(expression, resolvable->Version())) {
			return true;
		}
	}
	return false;
}


// Returns whether the package might satisfy the given expression, i.e. whether
// the solver could have picked it for it. Errs on the side of a match, so that
// in doubt a package is kept.
static bool
might_satisfy(const BPackageInfo& info,
	const BPackageResolvableExpression& expression)
{
	BString name = expression.Name();
	if (name.StartsWith("pkg:"))
		name.Remove(0, 4);
	if (info.Name() == name)
		return might_satisfy(expression, info.Version(), BPackageVersion());

	int32 count = info.ProvidesList().CountItems();
	for (int32 i = 0; i < count; i++) {
		const BPackageResolvable* provides = info.ProvidesList().ItemAt(i);
		if (provides->Name() == name
			&& might_satisfy(expression, provides->Version(),
				provides->CompatibleVersion())) {
			return true;
		}
	}

	return false;
}


static const char*
crossing_reason(int32 rule)
{
	switch (rule) {
		case RengaBoundary::RULE_SAME_NAME:
			return "same name";
		case RengaBoundary::RULE_REPLACED_UNDER_OTHER_NAME:
			return "replaces it or conflicts with it";
		case RengaBoundary::RULE_REMOVED_BY_FOREIGN_INSTALL:
			return "the Renga one would be removed by this change";
		case RengaBoundary::RULE_SHADOW:
			return "would be found first (shadow)";
		case RengaBoundary::RULE_LISTED_SYSTEM_NAME:
			return "a system package of this Renga image";
		default:
			return "crossing";
	}
}


// #pragma mark - BPackageManager


BPackageManager::BPackageManager(BPackageInstallationLocation location,
	InstallationInterface* installationInterface,
	UserInteractionHandler* userInteractionHandler)
	:
	fDebugLevel(0),
	fLocation(location),
	fSolver(NULL),
	fSystemRepository(new (std::nothrow) InstalledRepository("system",
		B_PACKAGE_INSTALLATION_LOCATION_SYSTEM, -1)),
	fHomeRepository(new (std::nothrow) InstalledRepository("home",
		B_PACKAGE_INSTALLATION_LOCATION_HOME, -3)),
	fInstalledRepositories(10),
	fOtherRepositories(10),
	fLocalRepository(new (std::nothrow) MiscLocalRepository),
	fTransactions(5),
	fInstallationInterface(installationInterface),
	fUserInteractionHandler(userInteractionHandler),
	fRengaBoundary(new (std::nothrow) RengaBoundaryState)
{
}


BPackageManager::~BPackageManager()
{
	delete fSolver;
	delete fSystemRepository;
	delete fHomeRepository;
	delete fLocalRepository;
	delete fRengaBoundary;
}


void
BPackageManager::Init(uint32 flags)
{
	if (fSolver != NULL)
		return;

	// create the solver
	status_t error = BSolver::Create(fSolver);
	if (error != B_OK)
		DIE(error, "Failed to create solver");

	if (fSystemRepository == NULL || fHomeRepository == NULL
		|| fLocalRepository == NULL || fRengaBoundary == NULL) {
		throw std::bad_alloc();
	}

	_InitRengaBoundary();

	fSolver->SetDebugLevel(fDebugLevel);

	BRepositoryBuilder(*fLocalRepository).AddToSolver(fSolver, false);

	// add installation location repositories
	if ((flags & B_ADD_INSTALLED_REPOSITORIES) != 0) {
		// We add only the repository of our actual installation location as the
		// "installed" repository. The repositories for the more general
		// installation locations are added as regular repositories, but with
		// better priorities than the actual (remote) repositories. This
		// prevents the solver from showing conflicts when a package in a more
		// specific installation location overrides a package in a more general
		// one. Instead any requirement that is already installed in a more
		// general installation location will turn up as to be installed as
		// well. But we can easily filter those out.
		_AddInstalledRepository(fSystemRepository);

		if (!fSystemRepository->IsInstalled()) {
			// Only add the home repository if the directory exists
			BPath path;
			status_t error = find_directory(B_USER_PACKAGES_DIRECTORY, &path);
			if (error == B_OK && BEntry(path.Path()).Exists())
				_AddInstalledRepository(fHomeRepository);
		}
	}

	// add other repositories
	if ((flags & B_ADD_REMOTE_REPOSITORIES) != 0) {
		// A package held in either location is held for both: a home package
		// mustn't replace a held system package either.
		_ReadPackageNames(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM,
			kHeldPackagesFileName, fHeldPackages);
		BStringList homeHeld;
		_ReadPackageNames(B_PACKAGE_INSTALLATION_LOCATION_HOME,
			kHeldPackagesFileName, homeHeld);
		if (!fHeldPackages.Add(homeHeld))
			throw std::bad_alloc();

		BPackageRoster roster;
		BStringList repositoryNames;
		error = roster.GetRepositoryNames(repositoryNames);
		if (error != B_OK) {
			fUserInteractionHandler->Warn(error,
				B_TRANSLATE("Failed to get repository names"));
		}

		int32 repositoryNameCount = repositoryNames.CountStrings();
		for (int32 i = 0; i < repositoryNameCount; i++) {
			_AddRemoteRepository(roster, repositoryNames.StringAt(i),
				(flags & B_REFRESH_REPOSITORIES) != 0);
		}
	}
}


void
BPackageManager::SetDebugLevel(int32 level)
{
	fDebugLevel = level;

	if (fSolver != NULL)
		fSolver->SetDebugLevel(fDebugLevel);
}


void
BPackageManager::Install(const char* const* packages, int packageCount, bool refresh)
{
	BSolverPackageSpecifierList packagesToInstall;
	_AddPackageSpecifiers(packages, packageCount, packagesToInstall);
	Install(packagesToInstall, refresh);
}


void
BPackageManager::Install(const BSolverPackageSpecifierList& packages, bool refresh)
{
	uint32 flags = B_ADD_INSTALLED_REPOSITORIES | B_ADD_REMOTE_REPOSITORIES;
	if (refresh)
		flags |= B_REFRESH_REPOSITORIES;

	Init(flags);
	fRengaBoundary->specifiers = &packages;

	// remember what was asked for and what is installed already, so that the
	// packages pulled in only as dependencies can be told apart
	BStringList requestedPackages;
	_GetPackageNames(packages, requestedPackages);
	BStringList installedPackages;
	get_package_names(InstallationRepository(), installedPackages);

	// solve
	const BSolverPackageSpecifier* unmatchedSpecifier;
	status_t error = fSolver->Install(packages, &unmatchedSpecifier);
	if (error != B_OK) {
		// what was hidden may be why nothing matched
		_ReportHiddenForeignCandidates(false);
		if (unmatchedSpecifier != NULL) {
			DIE(error, "Failed to find a match for \"%s\"",
				unmatchedSpecifier->SelectString().String());
		} else
			DIE(error, "Failed to compute packages to install");
	}

	_HandleProblems();

	// install/uninstall packages
	_AnalyzeResult();
	try {
		_ConfirmChanges();
	} catch (BNothingToDoException&) {
		// Asking for a package that is already installed as a dependency
		// still marks it as explicitly installed.
		_UpdateAutoInstalledPackages(requestedPackages, installedPackages);
		throw;
	}
	_ApplyPackageChanges();
	fRengaBoundary->specifiers = NULL;
	_UpdateAutoInstalledPackages(requestedPackages, installedPackages);
}


void
BPackageManager::Uninstall(const char* const* packages, int packageCount)
{
	BSolverPackageSpecifierList packagesToUninstall;
	if (!packagesToUninstall.AppendSpecifiers(packages, packageCount))
		throw std::bad_alloc();
	Uninstall(packagesToUninstall);
}


void
BPackageManager::Uninstall(const BSolverPackageSpecifierList& packages)
{
	Init(B_ADD_INSTALLED_REPOSITORIES);

	// find the packages that match the specification
	const BSolverPackageSpecifier* unmatchedSpecifier;
	PackageList foundPackages;
	status_t error = fSolver->FindPackages(packages,
		BSolver::B_FIND_INSTALLED_ONLY, foundPackages, &unmatchedSpecifier);
	if (error != B_OK) {
		if (unmatchedSpecifier != NULL) {
			DIE(error, "Failed to find a match for \"%s\"",
				unmatchedSpecifier->SelectString().String());
		} else
			DIE(error, "Failed to compute packages to uninstall");
	}

	_UninstallPackages(foundPackages, IsAutoremoveOnUninstallEnabled());
}


static const char* const kAutoremoveSettingsFileName = "package-autoremove";


/*static*/ bool
BPackageManager::IsAutoremoveOnUninstallEnabled()
{
	BPath path;
	if (find_directory(B_SYSTEM_SETTINGS_DIRECTORY, &path) != B_OK
		|| path.Append(kAutoremoveSettingsFileName) != B_OK) {
		return true;
	}
	void* handle = load_driver_settings(path.Path());
	if (handle == NULL)
		return true;
	bool enabled = get_driver_boolean_parameter(handle, "on_uninstall", true,
		true);
	unload_driver_settings(handle);
	return enabled;
}


/*static*/ status_t
BPackageManager::SetAutoremoveOnUninstall(bool enabled)
{
	BPath path;
	status_t error = find_directory(B_SYSTEM_SETTINGS_DIRECTORY, &path);
	if (error != B_OK || (error = path.Append(kAutoremoveSettingsFileName))
			!= B_OK) {
		return error;
	}

	BString text;
	text << "# Whether uninstalling also removes the dependencies nothing\n"
		"# needs anymore (pkgman, Renga Depot)\n"
		"on_uninstall " << (enabled ? "on" : "off") << "\n";

	// written to a temporary file of its own, then renamed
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


void
BPackageManager::Autoremove()
{
	Init(B_ADD_INSTALLED_REPOSITORIES);

	PackageList orphanedPackages;
	_AddOrphanedPackages(orphanedPackages);
	if (orphanedPackages.IsEmpty())
		throw BNothingToDoException();

	_UninstallPackages(orphanedPackages, true);
}


void
BPackageManager::_UninstallPackages(PackageList& foundPackages,
	bool removeOrphans)
{
	InstalledRepository& installationRepository = InstallationRepository();
	status_t error;
	int32 disabledCount = 0;
	for (;;) {
		// Determine the inverse base package closure for the found packages
		// and add the auto-installed packages nothing needs anymore, until
		// neither adds another package.
// TODO: Optimize!
		int32 previousCount;
		do {
			previousCount = foundPackages.CountItems();

			bool foundAnotherPackage;
			do {
				foundAnotherPackage = false;
				int32 count = installationRepository.CountPackages();
				for (int32 i = 0; i < count; i++) {
					BSolverPackage* package
						= installationRepository.PackageAt(i);
					if (foundPackages.HasItem(package))
						continue;

					if (_FindBasePackage(foundPackages, package->Info()) >= 0) {
						foundPackages.AddItem(package);
						foundAnotherPackage = true;
					}
				}
			} while (foundAnotherPackage);

			if (removeOrphans)
				_AddOrphanedPackages(foundPackages);
		} while (foundPackages.CountItems() != previousCount);

		// remove the packages from the repository
		for (; disabledCount < foundPackages.CountItems(); disabledCount++) {
			installationRepository.DisablePackage(
				foundPackages.ItemAt(disabledCount));
		}

		// The packages that need the removed ones have to go as well, which
		// may leave more auto-installed packages that nothing needs.
		error = fSolver->VerifyInstallation(BSolver::B_VERIFY_ALLOW_UNINSTALL);
		if (error != B_OK)
			DIE(error, "Failed to compute packages to uninstall");

		_HandleProblems();

		BSolverResult result;
		error = fSolver->GetResult(result);
		if (error != B_OK)
			DIE(error, "Failed to compute packages to uninstall");

		bool foundDependentPackage = false;
		for (int32 i = 0; const BSolverResultElement* element
				= result.ElementAt(i); i++) {
			BSolverPackage* package = element->Package();
			if (element->Type() != BSolverResultElement::B_TYPE_UNINSTALL
				|| package->Repository() != &installationRepository
				|| foundPackages.HasItem(package)) {
				continue;
			}
			if (!foundPackages.AddItem(package))
				throw std::bad_alloc();
			foundDependentPackage = true;
		}

		if (!foundDependentPackage)
			break;
	}

	for (;;) {
		error = fSolver->VerifyInstallation(BSolver::B_VERIFY_ALLOW_UNINSTALL);
		if (error != B_OK)
			DIE(error, "Failed to compute packages to uninstall");

		_HandleProblems();

		// (virtually) apply the result to this repository
		_AnalyzeResult();

		for (int32 i = foundPackages.CountItems() - 1; i >= 0; i--) {
			if (!installationRepository.PackagesToDeactivate()
					.AddItem(foundPackages.ItemAt(i))) {
				throw std::bad_alloc();
			}
		}

		installationRepository.ApplyChanges();

		// verify the next specific respository
		if (!_NextSpecificInstallationLocation())
			break;

		foundPackages.MakeEmpty();

		// NOTE: In theory, after verifying a more specific location, it would
		// be more correct to compute the inverse base package closure for the
		// packages we need to uninstall and (if anything changed) verify again.
		// In practice, however, base packages are always required with an exact
		// version (ATM). If that base package still exist in a more general
		// location (the only reason why the package requiring the base package
		// wouldn't be marked to be uninstalled as well) there shouldn't have
		// been any reason to remove it from the more specific location in the
		// first place.
	}

	_ConfirmChanges(true);
	_ApplyPackageChanges(true);

	// forget about the removed packages
	for (int32 i = 0;
			InstalledRepository* repository = fInstalledRepositories.ItemAt(i);
			i++) {
		BStringList autoInstalled;
		_ReadPackageNames(repository->Location(),
			kAutoInstalledPackagesFileName, autoInstalled);

		bool changed = false;
		PackageList& packagesToDeactivate = repository->PackagesToDeactivate();
		for (int32 k = 0; BSolverPackage* package
				= packagesToDeactivate.ItemAt(k); k++) {
			changed |= autoInstalled.Remove(package->Name());
		}

		if (changed
			&& _WritePackageNames(repository->Location(),
				kAutoInstalledPackagesFileName,
				autoInstalled) != B_OK) {
			fUserInteractionHandler->Warn(B_OK, B_TRANSLATE("Failed to write "
				"the list of auto-installed packages"));
		}
	}
}


void
BPackageManager::Update(const char* const* packages, int packageCount)
{
	Update(packages, packageCount, true);
}


void
BPackageManager::Update(const char* const* packages, int packageCount,
	bool refresh)
{
	BSolverPackageSpecifierList packagesToUpdate;
	_AddPackageSpecifiers(packages, packageCount, packagesToUpdate);
	Update(packagesToUpdate, refresh);
}


void
BPackageManager::Update(const BSolverPackageSpecifierList& packages)
{
	Update(packages, true);
}


void
BPackageManager::Update(const BSolverPackageSpecifierList& packages,
	bool refresh)
{
	uint32 flags = B_ADD_INSTALLED_REPOSITORIES | B_ADD_REMOTE_REPOSITORIES;
	if (refresh)
		flags |= B_REFRESH_REPOSITORIES;
	Init(flags);
	fRengaBoundary->specifiers = &packages;
	fRengaBoundary->updateMode = true;

	// Requested packages that aren't installed yet are installed as well, new
	// dependencies must be told apart from those. Updating a package doesn't
	// change why it is installed, though.
	BStringList installedPackages;
	get_package_names(InstallationRepository(), installedPackages);
	BStringList requestedPackages;
	_GetPackageNames(packages, requestedPackages);
	requestedPackages.Remove(installedPackages);

	// solve
	const BSolverPackageSpecifier* unmatchedSpecifier;
	status_t error = fSolver->Update(packages, true,
		&unmatchedSpecifier);
	if (error != B_OK) {
		_ReportHiddenForeignCandidates(false);
		if (unmatchedSpecifier != NULL) {
			DIE(error, "Failed to find a match for \"%s\"",
				unmatchedSpecifier->SelectString().String());
		} else
			DIE(error, "Failed to compute packages to update");
	}

	_HandleProblems();

	// install/uninstall packages
	_AnalyzeResult();
	_ConfirmChanges();
	_ApplyPackageChanges();
	fRengaBoundary->specifiers = NULL;
	_UpdateAutoInstalledPackages(requestedPackages, installedPackages);
}


void
BPackageManager::FullSync()
{
	FullSync(true);
}


void
BPackageManager::FullSync(bool refresh)
{
	uint32 flags = B_ADD_INSTALLED_REPOSITORIES | B_ADD_REMOTE_REPOSITORIES;
	if (refresh)
		flags |= B_REFRESH_REPOSITORIES;
	Init(flags);
	fRengaBoundary->updateMode = true;

	BStringList installedPackages;
	get_package_names(InstallationRepository(), installedPackages);

	// What the repositories have of the held packages has been left out, so
	// they are orphans to the solver, which may uninstall them when they are
	// in the way. Locking them makes that a problem instead.
	BStringList heldInstalled;
	for (int32 i = 0; i < fHeldPackages.CountStrings(); i++) {
		const BString& name = fHeldPackages.StringAt(i);
		if (installed_package_named(InstallationRepository(), name) != NULL
			&& !heldInstalled.Add(name)) {
			throw std::bad_alloc();
		}
	}

	// solve
	// (BSolver's vtable is left alone, add-only ABI: the libsolv solver
	// offers the full sync that keeps packages as a private interface.)
	BPackageKit::BPrivate::SolverKeepInstalled* keeper
		= dynamic_cast<BPackageKit::BPrivate::SolverKeepInstalled*>(fSolver);
	status_t error = keeper != NULL && !heldInstalled.IsEmpty()
		? keeper->FullSync(heldInstalled) : fSolver->FullSync();
	if (error != B_OK) {
		_ReportHiddenForeignCandidates(false);
		DIE(error, "Failed to compute packages to synchronize");
	}

	_HandleProblems();

	// install/uninstall packages
	_AnalyzeResult();
	_ConfirmChanges();
	_ApplyPackageChanges();
	_UpdateAutoInstalledPackages(BStringList(), installedPackages);
}


void
BPackageManager::VerifyInstallation()
{
	Init(B_ADD_INSTALLED_REPOSITORIES | B_ADD_REMOTE_REPOSITORIES
		| B_REFRESH_REPOSITORIES);

	for (;;) {
		status_t error = fSolver->VerifyInstallation();
		if (error != B_OK)
			DIE(error, "Failed to compute package dependencies");

		_HandleProblems();

		// (virtually) apply the result to this repository
		_AnalyzeResult();
		InstallationRepository().ApplyChanges();

		// verify the next specific respository
		if (!_NextSpecificInstallationLocation())
			break;
	}

	_ConfirmChanges();
	_ApplyPackageChanges();
}


void
BPackageManager::SetAutoInstalled(const char* const* packages,
	int packageCount, bool autoInstalled)
{
	Init(B_ADD_INSTALLED_REPOSITORIES);

	BSolverPackageSpecifierList specifiers;
	if (!specifiers.AppendSpecifiers(packages, packageCount))
		throw std::bad_alloc();

	const BSolverPackageSpecifier* unmatchedSpecifier;
	PackageList foundPackages;
	status_t error = fSolver->FindPackages(specifiers,
		BSolver::B_FIND_INSTALLED_ONLY, foundPackages, &unmatchedSpecifier);
	if (error != B_OK) {
		if (unmatchedSpecifier != NULL) {
			DIE(error, "Failed to find a match for \"%s\"",
				unmatchedSpecifier->SelectString().String());
		} else
			DIE(error, "Failed to find packages to mark");
	}

	BPackageInstallationLocation location = InstallationRepository().Location();
	BStringList autoInstalledPackages;
	_ReadPackageNames(location, kAutoInstalledPackagesFileName,
		autoInstalledPackages);

	bool changed = false;
	for (int32 i = 0; BSolverPackage* package = foundPackages.ItemAt(i); i++) {
		if (!autoInstalled) {
			changed |= autoInstalledPackages.Remove(package->Name());
		} else if (!autoInstalledPackages.HasString(package->Name())) {
			if (!autoInstalledPackages.Add(package->Name()))
				throw std::bad_alloc();
			changed = true;
		}
	}

	if (!changed)
		throw BNothingToDoException();

	error = _WritePackageNames(location, kAutoInstalledPackagesFileName,
		autoInstalledPackages);
	if (error != B_OK)
		DIE(error, "Failed to write the list of auto-installed packages");
}


/*!	Holds installed packages at their version, or releases them. Held
	packages aren't updated, replaced or reinstalled from a repository; a
	package file can still be installed over them on purpose.
*/
void
BPackageManager::SetHeld(const char* const* packages, int packageCount,
	bool held)
{
	Init(B_ADD_INSTALLED_REPOSITORIES);

	InstalledRepository& installationRepository = InstallationRepository();
	BPackageInstallationLocation location = installationRepository.Location();
	BStringList heldPackages;
	_ReadPackageNames(location, kHeldPackagesFileName, heldPackages);

	bool changed = false;
	for (int i = 0; i < packageCount; i++) {
		BString name(packages[i]);
		if (!held) {
			// also when it has been uninstalled since
			changed |= heldPackages.Remove(name);
			continue;
		}

		if (installed_package_named(installationRepository, name) == NULL)
			DIE(B_ENTRY_NOT_FOUND, "%s isn't installed", name.String());
		if (!heldPackages.HasString(name)) {
			if (!heldPackages.Add(name))
				throw std::bad_alloc();
			changed = true;
		}
	}

	if (!changed)
		throw BNothingToDoException();

	status_t error = _WritePackageNames(location, kHeldPackagesFileName,
		heldPackages);
	if (error != B_OK)
		DIE(error, "Failed to write the list of held packages");
}


/*static*/ void
BPackageManager::ReadHeldPackages(BPackageInstallationLocation location,
	BStringList& _packages)
{
	_ReadPackageNames(location, kHeldPackagesFileName, _packages);
}


void
BPackageManager::GetHeldPackages(BStringList& _packages)
{
	Init(B_ADD_INSTALLED_REPOSITORIES);
	_ReadPackageNames(InstallationRepository().Location(),
		kHeldPackagesFileName, _packages);
}


BPackageManager::InstalledRepository&
BPackageManager::InstallationRepository()
{
	if (fInstalledRepositories.IsEmpty())
		DIE("No installation repository");

	return *fInstalledRepositories.LastItem();
}


void
BPackageManager::JobStarted(BSupportKit::BJob* job)
{
	if (dynamic_cast<FetchFileJob*>(job) != NULL) {
		FetchFileJob* fetchJob = (FetchFileJob*)job;
		fUserInteractionHandler->ProgressPackageDownloadStarted(
			fetchJob->DownloadFileName());
	} else if (dynamic_cast<ValidateChecksumJob*>(job) != NULL) {
		fUserInteractionHandler->ProgressPackageChecksumStarted(
			job->Title().String());
	}
}


void
BPackageManager::JobProgress(BSupportKit::BJob* job)
{
	if (dynamic_cast<FetchFileJob*>(job) != NULL) {
		FetchFileJob* fetchJob = (FetchFileJob*)job;
		try {
			fUserInteractionHandler->ProgressPackageDownloadActive(
				fetchJob->DownloadFileName(), fetchJob->DownloadProgress(),
				fetchJob->DownloadBytes(), fetchJob->DownloadTotalBytes());
		} catch (BAbortedByUserException&) {
			fetchJob->Stop();
		}
	}
}


void
BPackageManager::JobSucceeded(BSupportKit::BJob* job)
{
	if (dynamic_cast<FetchFileJob*>(job) != NULL) {
		FetchFileJob* fetchJob = (FetchFileJob*)job;
		fUserInteractionHandler->ProgressPackageDownloadComplete(
			fetchJob->DownloadFileName());
	} else if (dynamic_cast<ValidateChecksumJob*>(job) != NULL) {
		fUserInteractionHandler->ProgressPackageChecksumComplete(
			job->Title().String());
	}
}


void
BPackageManager::_HandleProblems()
{
	while (fSolver->HasProblems()) {
		// a hidden candidate that provides what a problem misses
		_ReportHiddenForeignCandidates(true);
		fUserInteractionHandler->HandleProblems();

		status_t error = fSolver->SolveAgain();
		if (error != B_OK)
			DIE(error, "Failed to recompute packages to un/-install");
	}
}


void
BPackageManager::_AnalyzeResult()
{
	BSolverResult result;
	status_t error = fSolver->GetResult(result);
	if (error != B_OK)
		DIE(error, "Failed to compute packages to un/-install");

	InstalledRepository& installationRepository = InstallationRepository();
	PackageList& packagesToActivate
		= installationRepository.PackagesToActivate();
	PackageList& packagesToDeactivate
		= installationRepository.PackagesToDeactivate();

	PackageList potentialBasePackages;

	for (int32 i = 0; const BSolverResultElement* element = result.ElementAt(i);
			i++) {
		BSolverPackage* package = element->Package();

		switch (element->Type()) {
			case BSolverResultElement::B_TYPE_INSTALL:
			{
				PackageList& packageList
					= dynamic_cast<InstalledRepository*>(package->Repository())
							!= NULL
						? potentialBasePackages
						: packagesToActivate;
				if (!packageList.AddItem(package))
					throw std::bad_alloc();
				break;
			}

			case BSolverResultElement::B_TYPE_UNINSTALL:
				if (!packagesToDeactivate.AddItem(package))
					throw std::bad_alloc();
				break;
		}
	}

	// Make sure base packages are installed in the same location.
	for (int32 i = 0; i < packagesToActivate.CountItems(); i++) {
		BSolverPackage* package = packagesToActivate.ItemAt(i);
		int32 index = _FindBasePackage(potentialBasePackages, package->Info());
		if (index < 0)
			continue;

		BSolverPackage* basePackage = potentialBasePackages.RemoveItemAt(index);
		if (!packagesToActivate.AddItem(basePackage))
			throw std::bad_alloc();
	}

	fInstallationInterface->ResultComputed(installationRepository);

	// Renga: no package from another source may replace or shadow a Renga
	// package without an override; throws BPackageBoundaryException
	_CheckRengaBoundary(installationRepository);
}


void
BPackageManager::_ConfirmChanges(bool fromMostSpecific)
{
	// What was hidden and matters, also when nothing is left to do (the
	// Renga package was kept).
	_ReportHiddenForeignCandidates(false);

	// check, if there are any changes at all
	int32 count = fInstalledRepositories.CountItems();
	bool hasChanges = false;
	for (int32 i = 0; i < count; i++) {
		if (fInstalledRepositories.ItemAt(i)->HasChanges()) {
			hasChanges = true;
			break;
		}
	}

	if (!hasChanges)
		throw BNothingToDoException();

	fUserInteractionHandler->ConfirmChanges(fromMostSpecific);
}


void
BPackageManager::_ApplyPackageChanges(bool fromMostSpecific)
{
	int32 count = fInstalledRepositories.CountItems();
	if (fromMostSpecific) {
		for (int32 i = count - 1; i >= 0; i--)
			_PreparePackageChanges(*fInstalledRepositories.ItemAt(i));
	} else {
		for (int32 i = 0; i < count; i++)
			_PreparePackageChanges(*fInstalledRepositories.ItemAt(i));
	}

	for (int32 i = 0; Transaction* transaction = fTransactions.ItemAt(i); i++)
		_CommitPackageChanges(*transaction);

// TODO: Clean up the transaction directories on error!
}


void
BPackageManager::_PreparePackageChanges(
	InstalledRepository& installationRepository)
{
	if (!installationRepository.HasChanges())
		return;

	PackageList& packagesToActivate
		= installationRepository.PackagesToActivate();
	PackageList& packagesToDeactivate
		= installationRepository.PackagesToDeactivate();

	// create the transaction
	Transaction* transaction = new Transaction(installationRepository);
	if (!fTransactions.AddItem(transaction)) {
		delete transaction;
		throw std::bad_alloc();
	}

	status_t error = fInstallationInterface->PrepareTransaction(*transaction);
	if (error != B_OK)
		DIE(error, "Failed to create transaction");

	// download the new packages and prepare the transaction
	for (int32 i = 0; BSolverPackage* package = packagesToActivate.ItemAt(i);
		i++) {
		// get package URL and target entry

		BString fileName(package->Info().FileName());
		if (fileName.IsEmpty())
			throw std::bad_alloc();

		BEntry entry;
		error = entry.SetTo(&transaction->TransactionDirectory(), fileName);
		if (error != B_OK)
			DIE(error, "Failed to create package entry");

		RemoteRepository* remoteRepository
			= dynamic_cast<RemoteRepository*>(package->Repository());
		if (remoteRepository != NULL) {
			bool reusingDownload = false;

			// Check for matching files in already existing transaction
			// directories
			BPath path(&transaction->TransactionDirectory());
			BPath parent;
			if (path.GetParent(&parent) == B_OK) {
				BString globPath = parent.Path();
				globPath << "/*/" << fileName;
				glob_t globbuf;
				if (glob(globPath.String(), GLOB_NOSORT, NULL, &globbuf) == 0) {
					off_t bestSize = 0;
					const char* bestFile = NULL;

					// If there are multiple matching files, pick the largest
					// one (the others are most likely partial downloads)
					for (size_t i = 0; i < globbuf.gl_pathc; i++) {
						off_t size = 0;
						BNode node(globbuf.gl_pathv[i]);
						if (node.GetSize(&size) == B_OK && size > bestSize) {
							bestSize = size;
							bestFile = globbuf.gl_pathv[i];
						}
					}

					// Copy the selected file into our own transaction directory
					path.Append(fileName);
					if (bestFile != NULL && BCopyEngine().CopyEntry(bestFile,
						path.Path()) == B_OK) {
						reusingDownload = true;
						printf("Re-using download '%s' from previous "
							"transaction%s\n", bestFile,
							FetchUtils::IsDownloadCompleted(
								path.Path()) ? "" : " (partial)");
					}
					globfree(&globbuf);
				}
			}

			// download the package (this will resume the download if the
			// file already exists)
			BString url = remoteRepository->Config().PackagesURL();
			url << '/' << fileName;

			status_t error;
retryDownload:
			error = DownloadPackage(url, entry,
				package->Info().Checksum());
			if (error != B_OK) {
				if (error == B_BAD_DATA || error == ERANGE) {
					// B_BAD_DATA is returned when there is a checksum
					// mismatch. Make sure this download is not re-used.
					entry.Remove();

					if (reusingDownload) {
						// Maybe the download we reused had some problem.
						// Try again, this time without reusing the download.
						printf("\nPrevious download '%s' was invalid. Redownloading.\n",
							path.Path());
						reusingDownload = false;
						goto retryDownload;
					}
				}
				DIE(error, "Failed to download package %s",
					package->Info().Name().String());
			}
		} else if (package->Repository() != &installationRepository) {
			// clone the existing package
			LocalRepository* localRepository
				= dynamic_cast<LocalRepository*>(package->Repository());
			if (localRepository == NULL) {
				DIE("Internal error: repository %s is not a local repository",
					package->Repository()->Name().String());
			}
			_ClonePackageFile(localRepository, package, entry);
		}

		// add package to transaction
		if (!transaction->ActivationTransaction().AddPackageToActivate(
				fileName)) {
			throw std::bad_alloc();
		}
	}

	for (int32 i = 0; BSolverPackage* package = packagesToDeactivate.ItemAt(i);
		i++) {
		// add package to transaction
		if (!transaction->ActivationTransaction().AddPackageToDeactivate(
				package->Info().FileName())) {
			throw std::bad_alloc();
		}
	}

	// Renga (M-4 PR 3): the replacements the override confirmed in this
	// location, exactly the pairs of the plan the user saw. package_daemon
	// refuses any crossing whose pair is missing (section 2, layer 2).
	if (fRengaBoundary != NULL && fRengaBoundary->guardEnabled) {
		int32 location = boundary_location(
			installationRepository.Location());
		for (int32 i = 0; const RengaCrossing* crossing
				= fRengaBoundary->crossings.ItemAt(i); i++) {
			if (!crossing->allowed
				|| boundary_location(crossing->location) != location) {
				continue;
			}
			if (!transaction->ActivationTransaction().AddConfirmedReplacement(
					crossing->confirmationPair)) {
				throw std::bad_alloc();
			}
		}
	}
}


void
BPackageManager::_CommitPackageChanges(Transaction& transaction)
{
	InstalledRepository& installationRepository = transaction.Repository();

	fUserInteractionHandler->ProgressStartApplyingChanges(
		installationRepository);

	// commit the transaction
	BCommitTransactionResult transactionResult;
	status_t error = fInstallationInterface->CommitTransaction(transaction,
		transactionResult);
	if (error != B_OK)
		DIE(error, "Failed to commit transaction");
	if (transactionResult.Error() != B_TRANSACTION_OK)
		DIE(transactionResult);

	fUserInteractionHandler->ProgressTransactionCommitted(
		installationRepository, transactionResult);

	BEntry transactionDirectoryEntry;
	if ((error = transaction.TransactionDirectory()
			.GetEntry(&transactionDirectoryEntry)) != B_OK
		|| (error = transactionDirectoryEntry.Remove()) != B_OK) {
		fUserInteractionHandler->Warn(error,
			B_TRANSLATE("Failed to remove transaction directory"));
	}

	fUserInteractionHandler->ProgressApplyingChangesDone(
		installationRepository);
}


void
BPackageManager::_ClonePackageFile(LocalRepository* repository,
	BSolverPackage* package, const BEntry& entry)
{
	// get source and destination path
	BPath sourcePath;
	repository->GetPackagePath(package, sourcePath);

	BPath destinationPath;
	status_t error = entry.GetPath(&destinationPath);
	if (error != B_OK) {
		DIE(error, "Failed to entry path of package file to install \"%s\"",
			package->Info().FileName().String());
	}

	// Copy the package. Ideally we would just hard-link it, but BFS doesn't
	// support that.
	error = BCopyEngine().CopyEntry(sourcePath.Path(), destinationPath.Path());
	if (error != B_OK)
		DIE(error, "Failed to copy package file \"%s\"", sourcePath.Path());
	else {
		BNode node(destinationPath.Path());
		node.SetOwner(getuid());
		node.SetGroup(getgid());
		node.SetPermissions(S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP |S_IROTH);
	}
}


int32
BPackageManager::_FindBasePackage(const PackageList& packages,
	const BPackageInfo& info)
{
	if (info.BasePackage().IsEmpty())
		return -1;

	// find the requirement matching the base package
	BPackageResolvableExpression* basePackage = NULL;
	int32 count = info.RequiresList().CountItems();
	for (int32 i = 0; i < count; i++) {
		BPackageResolvableExpression* require = info.RequiresList().ItemAt(i);
		if (require->Name() == info.BasePackage()) {
			basePackage = require;
			break;
		}
	}

	if (basePackage == NULL) {
		fUserInteractionHandler->Warn(B_OK, B_TRANSLATE("Package %s-%s "
			"doesn't have a matching requires for its base package \"%s\""),
			info.Name().String(), info.Version().ToString().String(),
			info.BasePackage().String());
		return -1;
	}

	// find the first package matching the base package requires
	count = packages.CountItems();
	for (int32 i = 0; i < count; i++) {
		BSolverPackage* package = packages.ItemAt(i);
		if (package->Name() == basePackage->Name()
			&& package->Info().Matches(*basePackage)) {
			return i;
		}
	}

	return -1;
}


void
BPackageManager::_AddOrphanedPackages(PackageList& packages)
{
	InstalledRepository& installationRepository = InstallationRepository();
	BStringList autoInstalled;
	_ReadPackageNames(installationRepository.Location(),
		kAutoInstalledPackagesFileName, autoInstalled);
	if (autoInstalled.IsEmpty())
		return;

	// Mark the auto-installed packages something still needs, starting from
	// the packages that stay and weren't auto-installed. A package is needed,
	// when a package that stays requires it, or when it supplements one (the
	// solver installs supplementing packages, e.g. documentation, on its own).
	// System packages never use home packages, so when working on the home
	// location, only the home packages count.
	std::vector<const BPackageInfo*> pendingPackages;
	int32 count = installationRepository.CountPackages();
	for (int32 i = 0; i < count; i++) {
		BSolverPackage* package = installationRepository.PackageAt(i);
		if (!packages.HasItem(package)
			&& !autoInstalled.HasString(package->Name())) {
			pendingPackages.push_back(&package->Info());
		}
	}

	// The home packages aren't loaded when working on the system location,
	// but they may depend on system packages all the same.
	BPackageInfoSet homePackages;
	if (installationRepository.Location()
			== B_PACKAGE_INSTALLATION_LOCATION_SYSTEM
		&& BPackageRoster().GetActivePackages(
			B_PACKAGE_INSTALLATION_LOCATION_HOME, homePackages) == B_OK) {
		BPackageInfoSet::Iterator it = homePackages.GetIterator();
		while (it.HasNext())
			pendingPackages.push_back(it.Next());
	}

	PackageList neededPackages;
	while (!pendingPackages.empty()) {
		const BPackageInfo* info = pendingPackages.back();
		pendingPackages.pop_back();

		for (int32 i = 0; i < count; i++) {
			BSolverPackage* package = installationRepository.PackageAt(i);
			if (packages.HasItem(package) || neededPackages.HasItem(package)
				|| !autoInstalled.HasString(package->Name())) {
				continue;
			}

			// Uninstalling a base package uninstalls the packages based on it
			// as well, so never let a version mismatch decide on that.
			bool needed = info->BasePackage() == package->Name();
			int32 requiresCount = info->RequiresList().CountItems();
			for (int32 k = 0; !needed && k < requiresCount; k++) {
				needed = might_satisfy(package->Info(),
					*info->RequiresList().ItemAt(k));
			}

			const BPackageInfo& packageInfo = package->Info();
			int32 supplementsCount = packageInfo.SupplementsList().CountItems();
			for (int32 k = 0; !needed && k < supplementsCount; k++) {
				needed = might_satisfy(*info,
					*packageInfo.SupplementsList().ItemAt(k));
			}

			if (!needed)
				continue;
			if (!neededPackages.AddItem(package))
				throw std::bad_alloc();
			pendingPackages.push_back(&packageInfo);
		}
	}

	// all other auto-installed packages are orphaned
	for (int32 i = 0; i < count; i++) {
		BSolverPackage* package = installationRepository.PackageAt(i);
		if (autoInstalled.HasString(package->Name())
			&& !packages.HasItem(package)
			&& !neededPackages.HasItem(package)) {
			if (!packages.AddItem(package))
				throw std::bad_alloc();
		}
	}
}


void
BPackageManager::_GetPackageNames(const BSolverPackageSpecifierList& packages,
	BStringList& _names)
{
	// Errors are ignored here, solving reports them in more detail.
	PackageList foundPackages;
	if (fSolver->FindPackages(packages, 0, foundPackages) != B_OK)
		return;

	for (int32 i = 0; BSolverPackage* package = foundPackages.ItemAt(i); i++) {
		if (!_names.HasString(package->Name()) && !_names.Add(package->Name()))
			throw std::bad_alloc();
	}
}


void
BPackageManager::_UpdateAutoInstalledPackages(
	const BStringList& requestedPackages, const BStringList& installedPackages)
{
	InstalledRepository& installationRepository = InstallationRepository();
	BStringList autoInstalled;
	_ReadPackageNames(installationRepository.Location(),
		kAutoInstalledPackagesFileName, autoInstalled);

	// newly installed packages nobody asked for are dependencies
	bool changed = false;
	PackageList& packagesToActivate
		= installationRepository.PackagesToActivate();
	for (int32 i = 0; BSolverPackage* package = packagesToActivate.ItemAt(i);
			i++) {
		const BString& name = package->Name();
		if (requestedPackages.HasString(name)
			|| installedPackages.HasString(name)
			|| autoInstalled.HasString(name)) {
			continue;
		}
		if (!autoInstalled.Add(name))
			throw std::bad_alloc();
		changed = true;
	}

	for (int32 i = 0; i < requestedPackages.CountStrings(); i++)
		changed |= autoInstalled.Remove(requestedPackages.StringAt(i));

	if (changed
		&& _WritePackageNames(installationRepository.Location(),
			kAutoInstalledPackagesFileName, autoInstalled) != B_OK) {
		fUserInteractionHandler->Warn(B_OK, B_TRANSLATE("Failed to write the "
			"list of auto-installed packages"));
	}
}


/*static*/ void
BPackageManager::_ReadPackageNames(BPackageInstallationLocation location,
	const char* fileName, BStringList& _packages)
{
	BPath path;
	if (get_administrative_file_path(location, fileName, path) != B_OK)
		return;

	// no file means no packages
	BFile file(path.Path(), B_READ_ONLY);
	off_t size;
	if (file.InitCheck() != B_OK || file.GetSize(&size) != B_OK || size == 0)
		return;

	BString content;
	char* buffer = content.LockBuffer(size);
	if (buffer == NULL)
		throw std::bad_alloc();
	ssize_t bytesRead = file.Read(buffer, size);
	content.UnlockBuffer(bytesRead > 0 ? bytesRead : 0);

	if (!content.Split("\n", true, _packages))
		throw std::bad_alloc();
}


status_t
BPackageManager::_WritePackageNames(BPackageInstallationLocation location,
	const char* fileName, const BStringList& packages)
{
	BPath path;
	status_t error = get_administrative_file_path(location, fileName, path);
	if (error != B_OK)
		return error;

	BString content = packages.Join("\n");
	if (!content.IsEmpty())
		content << '\n';

	// write to a temporary file first, so that the list is never cut short
	BString temporaryPath(path.Path());
	temporaryPath << ".tmp";
	BFile file(temporaryPath.String(),
		B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
	error = file.InitCheck();
	if (error == B_OK) {
		ssize_t written = file.Write(content.String(), content.Length());
		if (written < 0)
			error = written;
		else if (written != content.Length())
			error = B_IO_ERROR;
	}
	if (error == B_OK)
		error = file.Sync();
	file.Unset();
	if (error == B_OK)
		error = BEntry(temporaryPath.String()).Rename(path.Path(), true);

	if (error != B_OK)
		BEntry(temporaryPath.String()).Remove();
	return error;
}


void
BPackageManager::_AddInstalledRepository(InstalledRepository* repository)
{
	fInstallationInterface->InitInstalledRepository(*repository);

	BRepositoryBuilder(*repository)
		.AddToSolver(fSolver, repository->Location() == fLocation);
	repository->SetPriority(repository->InitialPriority());

	if (!fInstalledRepositories.AddItem(repository))
		throw std::bad_alloc();

	_SnapshotInstalledRepository(repository);
}


void
BPackageManager::_AddRemoteRepository(BPackageRoster& roster, const char* name,
	bool refresh)
{
	BRepositoryConfig config;
	status_t error = roster.GetRepositoryConfig(name, &config);
	if (error != B_OK) {
		fUserInteractionHandler->Warn(error, B_TRANSLATE(
			"Failed to get config for repository \"%s\". Skipping."), name);
		return;
	}

	BRepositoryCache cache;
	error = _GetRepositoryCache(roster, config, refresh, cache);
	if (error != B_OK) {
		fUserInteractionHandler->Warn(error, B_TRANSLATE(
			"Failed to get cache for repository \"%s\". Skipping."), name);
		return;
	}

	RemoteRepository* repository = new RemoteRepository(config);
	if (!fOtherRepositories.AddItem(repository)) {
		delete repository;
		throw std::bad_alloc();
	}

	BRepositoryBuilder builder(*repository, cache, config.Name());

	// The cache brings the priority from the repository's own repo.info.
	// The priority in the local configuration (shown by "pkgman list-repos",
	// set when the repository is added or by the image build) is the user's
	// or the distribution's choice and wins, unless it is unset.
	if (config.Priority() != BRepositoryConfig::kUnsetPriority)
		repository->SetPriority(config.Priority());

	// Renga: foreign candidates for installed Renga packages stay out of
	// the solver (M-4)
	_HideForeignCandidates(repository);

	// Held packages stay at the version installed: nothing this repository
	// has of them is considered.
	for (int32 i = repository->CountPackages() - 1; i >= 0; i--) {
		BSolverPackage* package = repository->PackageAt(i);
		if (fHeldPackages.HasString(package->Name()))
			repository->DeletePackage(package);
	}

	builder.AddToSolver(fSolver, false);
}


status_t
BPackageManager::_GetRepositoryCache(BPackageRoster& roster,
	const BRepositoryConfig& config, bool refresh, BRepositoryCache& _cache)
{
	if (!refresh && roster.GetRepositoryCache(config.Name(), &_cache) == B_OK)
		return B_OK;

	status_t error = RefreshRepository(config);
	if (error != B_OK) {
		fUserInteractionHandler->Warn(error, B_TRANSLATE(
			"Refreshing repository \"%s\" failed"), config.Name().String());
	}

	return roster.GetRepositoryCache(config.Name(), &_cache);
}


void
BPackageManager::_AddPackageSpecifiers(const char* const* searchStrings,
	int searchStringCount, BSolverPackageSpecifierList& specifierList)
{
	for (int i = 0; i < searchStringCount; i++) {
		const char* searchString = searchStrings[i];
		if (_IsLocalPackage(searchString)) {
			BSolverPackage* package = _AddLocalPackage(searchString);
			if (!specifierList.AppendSpecifier(package))
				throw std::bad_alloc();
		} else {
			if (!specifierList.AppendSpecifier(searchString))
				throw std::bad_alloc();
		}
	}
}


bool
BPackageManager::_IsLocalPackage(const char* fileName)
{
	// Simple heuristic: fileName contains ".hpkg" and there's actually a file
	// it refers to.
	struct stat st;
	return strstr(fileName, ".hpkg") != NULL && stat(fileName, &st) == 0
		&& S_ISREG(st.st_mode);
}


BSolverPackage*
BPackageManager::_AddLocalPackage(const char* fileName)
{
	if (fLocalRepository == NULL)
		throw std::bad_alloc();
	return fLocalRepository->AddLocalPackage(fileName);
}


bool
BPackageManager::_NextSpecificInstallationLocation()
{
	try {
		if (fLocation == B_PACKAGE_INSTALLATION_LOCATION_SYSTEM) {
			fLocation = B_PACKAGE_INSTALLATION_LOCATION_HOME;
			fSystemRepository->SetInstalled(false);
			_AddInstalledRepository(fHomeRepository);
			return true;
		}
	} catch (BFatalErrorException& e) {
		// No home repo. This is acceptable for example when we are in an haikuporter chroot.
	}

	return false;
}


status_t
BPackageManager::DownloadPackage(const BString& fileURL,
	const BEntry& targetEntry, const BString& checksum)
{
	BDecisionProvider provider;
	BContext context(provider, *this);
	return DownloadFileRequest(context, fileURL, targetEntry, checksum)
		.Process();
}


status_t
BPackageManager::RefreshRepository(const BRepositoryConfig& repoConfig)
{
	BDecisionProvider provider;
	BContext context(provider, *this);
	return BRefreshRepositoryRequest(context, repoConfig).Process();
}


// #pragma mark - Renga package boundary


void
BPackageManager::SetRengaBoundaryOverride(const BStringList& names)
{
	if (fRengaBoundary == NULL)
		throw std::bad_alloc();
	fRengaBoundary->overrideNames = names;
}


const BStringList&
BPackageManager::RengaBoundaryOverride() const
{
	static const BStringList kEmpty;
	return fRengaBoundary != NULL ? fRengaBoundary->overrideNames : kEmpty;
}


bool
BPackageManager::IsRengaBoundaryGuardEnabled() const
{
	return fRengaBoundary == NULL || fRengaBoundary->guardEnabled;
}


const BPackageManager::HiddenForeignCandidateList&
BPackageManager::HiddenForeignCandidates() const
{
	static const HiddenForeignCandidateList kEmpty;
	return fRengaBoundary != NULL ? fRengaBoundary->hidden : kEmpty;
}


const BPackageManager::RengaCrossingList&
BPackageManager::RengaCrossings() const
{
	static const RengaCrossingList kEmpty;
	return fRengaBoundary != NULL ? fRengaBoundary->crossings : kEmpty;
}


const BPackageManager::RengaCrossing*
BPackageManager::RengaCrossingFor(const BSolverPackage* package) const
{
	if (fRengaBoundary == NULL)
		return NULL;
	for (int32 i = 0;
			const RengaCrossing* crossing = fRengaBoundary->crossings.ItemAt(i);
			i++) {
		if (crossing->foreignPackage == package)
			return crossing;
	}
	return NULL;
}


BStringList
BPackageManager::RengaConfirmations() const
{
	BStringList pairs;
	if (fRengaBoundary == NULL || !fRengaBoundary->guardEnabled)
		return pairs;
	for (int32 i = 0;
			const RengaCrossing* crossing = fRengaBoundary->crossings.ItemAt(i);
			i++) {
		if (crossing->allowed && !pairs.HasString(crossing->confirmationPair))
			pairs.Add(crossing->confirmationPair);
	}
	return pairs;
}


BString
BPackageManager::RengaOrigin(const BSolverPackage* package) const
{
	BSolverRepository* repository = package->Repository();
	RemoteRepository* remote = dynamic_cast<RemoteRepository*>(repository);
	if (remote != NULL) {
		return RengaBoundary::Origin(package->Info(),
			remote->Config().Identifier());
	}
	if (dynamic_cast<MiscLocalRepository*>(repository) != NULL)
		return RengaBoundary::Origin(package->Info(), BString(), true);
	return RengaBoundary::Origin(package->Info(), BString());
}


/*!	Reads the switch and the image's list of system package names, once per
	manager. The installed packages follow with each installed repository
	(_SnapshotInstalledRepository()).
*/
void
BPackageManager::_InitRengaBoundary()
{
	RengaBoundaryState& state = *fRengaBoundary;
	if (state.initialized)
		return;
	state.initialized = true;
	state.guardEnabled = RengaBoundary::IsGuardEnabled();
	if (RengaBoundary::ReadSystemPackageNames(state.systemNames) != B_OK)
		state.systemNames.MakeEmpty();
}


/*!	Copies the packages \a repository has before any change: the "active"
	set of RengaBoundary::FindCrossings() and R, the Renga set (system and
	home; the system repository is always added, home when it is the
	installation location, which is the only case in which home packages
	can be crossed or shadowed).
*/
void
BPackageManager::_SnapshotInstalledRepository(InstalledRepository* repository)
{
	RengaBoundaryState& state = *fRengaBoundary;
	int32 location = boundary_location(repository->Location());

	for (int32 i = 0; i < state.active.CountItems(); i++) {
		if (state.active.ItemAt(i)->location == location)
			return;
				// already taken (VerifyInstallation() adds home later)
	}

	for (int32 i = 0; BSolverPackage* package = repository->PackageAt(i);
			i++) {
		BPackageInfo* info = new BPackageInfo(package->Info());
		if (!state.activeInfos.AddItem(info)) {
			delete info;
			throw std::bad_alloc();
		}
		RengaBoundary::Package* entry
			= new RengaBoundary::Package(info, location);
		if (!state.active.AddItem(entry)) {
			delete entry;
			throw std::bad_alloc();
		}
		if (!RengaBoundary::IsRengaPackage(*info))
			continue;

		int32 index = state.active.CountItems() - 1;
		state.rengaIndex.insert(std::make_pair(info->Name(), index));
		const BObjectList<BPackageResolvable, true>& provides
			= info->ProvidesList();
		for (int32 k = 0; k < provides.CountItems(); k++) {
			state.rengaIndex.insert(
				std::make_pair(provides.ItemAt(k)->Name(), index));
		}
		const BObjectList<BPackageResolvableExpression, true>& conflicts
			= info->ConflictsList();
		for (int32 k = 0; k < conflicts.CountItems(); k++) {
			state.rengaIndex.insert(
				std::make_pair(conflicts.ItemAt(k)->Name(), index));
		}
	}
}


/*!	The Renga side of a pair is in the override: the Renga package's name,
	or for a listed system package name that name. The foreign package's
	name never unlocks anything (architect decision, PR 2 review).
*/
bool
BPackageManager::_IsRengaOverridden(const BString& rengaName) const
{
	return !rengaName.IsEmpty()
		&& fRengaBoundary->overrideNames.HasString(rengaName);
}


/*!	Whether a foreign remote package \a info, installed in \a location,
	would be flagged by rules 1, 2 or 4 against the Renga set, or has a
	listed system package name, with no override covering it. Returns the
	rule (0 if none) and the Renga package (NULL for a listed name).
	Before the transaction nothing is deactivated, except that installing
	a package whose name is active in that location replaces it: that
	package is the "existing neighbour" of rule 4.
*/
int32
BPackageManager::_HidingRule(const BPackageInfo& info, int32 location,
	const BPackageInfo** _renga) const
{
	const RengaBoundaryState& state = *fRengaBoundary;
	*_renga = NULL;

	// The Renga packages that may be involved: by name, provides, replaces
	// and conflicts, both ways.
	std::set<int32> candidates;
	BStringList keys;
	keys.Add(info.Name());
	const BObjectList<BPackageResolvable, true>& provides
		= info.ProvidesList();
	for (int32 i = 0; i < provides.CountItems(); i++)
		keys.Add(provides.ItemAt(i)->Name());
	const BStringList& replaces = info.ReplacesList();
	for (int32 i = 0; i < replaces.CountStrings(); i++)
		keys.Add(entry_name(replaces.StringAt(i)));
	const BObjectList<BPackageResolvableExpression, true>& conflicts
		= info.ConflictsList();
	for (int32 i = 0; i < conflicts.CountItems(); i++)
		keys.Add(conflicts.ItemAt(i)->Name());
	for (int32 i = 0; i < keys.CountStrings(); i++) {
		std::pair<RengaBoundaryState::Index::const_iterator,
			RengaBoundaryState::Index::const_iterator> range
				= state.rengaIndex.equal_range(keys.StringAt(i));
		for (RengaBoundaryState::Index::const_iterator it = range.first;
				it != range.second; ++it) {
			candidates.insert(it->second);
		}
	}

	if (!candidates.empty()) {
		RengaBoundary::Package foreign(&info, location);
		RengaBoundary::PackageList neighbours(2);
		for (int32 i = 0; i < state.active.CountItems(); i++) {
			const RengaBoundary::Package* package = state.active.ItemAt(i);
			if (package->location == location
				&& package->info->Name() == info.Name()) {
				neighbours.AddItem(new RengaBoundary::Package(package->info,
					package->location));
			}
		}

		for (std::set<int32>::const_iterator it = candidates.begin();
				it != candidates.end(); ++it) {
			const RengaBoundary::Package* renga = state.active.ItemAt(*it);
			if (_IsRengaOverridden(renga->info->Name()))
				continue;
			int32 rule = 0;
			if (renga->location == location
				&& renga->info->Name() == info.Name()) {
				rule = RengaBoundary::RULE_SAME_NAME;
			} else if (renga->location == location
				&& RengaBoundary::ReplacesUnderOtherName(info, *renga->info)) {
				rule = RengaBoundary::RULE_REPLACED_UNDER_OTHER_NAME;
			} else if (RengaBoundary::IsShadow(foreign, *renga, neighbours))
				rule = RengaBoundary::RULE_SHADOW;
			if (rule != 0) {
				*_renga = renga->info;
				return rule;
			}
		}
	}

	if (RengaBoundary::IsSystemPackageName(state.systemNames, info.Name())
		&& !_IsRengaOverridden(info.Name())) {
		return RengaBoundary::RULE_LISTED_SYSTEM_NAME;
	}
	return 0;
}


/*!	Before solving (note, section 2, layer 1): takes every package of
	\a repository out that is not a Renga package and that _HidingRule()
	flags, and keeps it as a hidden candidate for the reports. Nothing is
	hidden with the switch off.
*/
void
BPackageManager::_HideForeignCandidates(RemoteRepository* repository)
{
	RengaBoundaryState& state = *fRengaBoundary;
	if (!state.guardEnabled)
		return;

	int32 location = boundary_location(fLocation);
	BString identifier = repository->Config().Identifier();
	for (int32 i = repository->CountPackages() - 1; i >= 0; i--) {
		BSolverPackage* package = repository->PackageAt(i);
		const BPackageInfo& info = package->Info();
		if (RengaBoundary::IsRengaPackage(info))
			continue;

		const BPackageInfo* renga;
		int32 rule = _HidingRule(info, location, &renga);
		if (rule == 0)
			continue;

		HiddenForeignCandidate* candidate
			= new(std::nothrow) HiddenForeignCandidate;
		if (candidate == NULL || !state.hiddenOwned.AddItem(candidate)) {
			delete candidate;
			throw std::bad_alloc();
		}
		if (!state.hidden.AddItem(candidate))
			throw std::bad_alloc();
		repository->RemovePackage(package);
		candidate->package = package;
		candidate->repositoryName = repository->Name();
		candidate->origin = RengaBoundary::Origin(info, identifier);
		candidate->rule = rule;
		if (renga != NULL) {
			candidate->rengaName = renga->Name();
			candidate->rengaVersion = renga->Version().ToString();
			candidate->rengaOrigin = RengaBoundary::Origin(*renga, BString());
		} else
			candidate->rengaName = info.Name();
	}
}


/*!	Passes the hidden candidates that matter now, and were not passed yet,
	to the UserInteractionHandler: newer than the Renga package of the same
	name (update, full-sync), matching a requested specifier, or, with
	\a withProblems, providing a dependency named in a solver problem.
*/
void
BPackageManager::_ReportHiddenForeignCandidates(bool withProblems)
{
	RengaBoundaryState& state = *fRengaBoundary;
	HiddenForeignCandidateList report(5);
	for (int32 i = 0;
			HiddenForeignCandidate* candidate = state.hidden.ItemAt(i); i++) {
		if (candidate->reported)
			continue;
		const BPackageInfo& info = candidate->package->Info();

		bool matters = false;
		if (state.updateMode && !candidate->rengaVersion.IsEmpty()
			&& candidate->rengaName == info.Name()) {
			BPackageVersion rengaVersion;
			matters = rengaVersion.SetTo(candidate->rengaVersion) == B_OK
				&& info.Version().Compare(rengaVersion) > 0;
		}
		if (!matters && state.specifiers != NULL) {
			for (int32 k = 0; const BSolverPackageSpecifier* specifier
					= state.specifiers->SpecifierAt(k); k++) {
				if (specifier_matches(*specifier, info)) {
					matters = true;
					break;
				}
			}
		}
		if (!matters && withProblems) {
			for (int32 k = 0; k < fSolver->CountProblems(); k++) {
				const BString& dependency
					= fSolver->ProblemAt(k)->Dependency().Name();
				if (!dependency.IsEmpty()
					&& package_provides(info, dependency)) {
					matters = true;
					break;
				}
			}
		}
		if (!matters)
			continue;

		candidate->reported = true;
		if (!report.AddItem(candidate))
			throw std::bad_alloc();
	}

	if (!report.IsEmpty())
		fUserInteractionHandler->ReportHiddenForeignCandidates(report);
}


/*!	After solving (note, section 2, layer 1): the crossings and shadows of
	\a repository's planned changes, whatever the solver mode and the
	packages' source. Each is recorded (RengaCrossings()); with the switch
	on, a crossing that the override does not cover refuses the plan with a
	BPackageBoundaryException that lists them all.
*/
void
BPackageManager::_CheckRengaBoundary(InstalledRepository& repository)
{
	RengaBoundaryState& state = *fRengaBoundary;
	int32 location = boundary_location(repository.Location());

	// this location's crossings of an earlier pass are replaced
	for (int32 i = state.crossings.CountItems() - 1; i >= 0; i--) {
		RengaCrossing* crossing = state.crossings.ItemAt(i);
		if (boundary_location(crossing->location) == location) {
			state.crossings.RemoveItemAt(i);
			state.crossingsOwned.RemoveItem(crossing, true);
		}
	}

	RengaBoundary::PackageList deactivated(10);
	RengaBoundary::PackageList activated(10);
	BObjectList<BSolverPackage> activatedPackages(10);
	PackageList& packagesToDeactivate = repository.PackagesToDeactivate();
	for (int32 i = 0; BSolverPackage* package = packagesToDeactivate.ItemAt(i);
			i++) {
		if (!deactivated.AddItem(
				new RengaBoundary::Package(&package->Info(), location))) {
			throw std::bad_alloc();
		}
	}
	PackageList& packagesToActivate = repository.PackagesToActivate();
	for (int32 i = 0; BSolverPackage* package = packagesToActivate.ItemAt(i);
			i++) {
		if (!activated.AddItem(
				new RengaBoundary::Package(&package->Info(), location))
			|| !activatedPackages.AddItem(package)) {
			throw std::bad_alloc();
		}
	}
	if (activated.IsEmpty())
		return;

	RengaBoundary::CrossingList crossings(5);
	status_t error = RengaBoundary::FindCrossings(state.active, deactivated,
		activated, &state.systemNames, crossings);
	if (error != B_OK)
		DIE(error, "Failed to check the plan against Renga's packages");

	BString refused;
	BStringList overrideNames;
	BStringList pairs;
	for (int32 i = 0;
			const RengaBoundary::Crossing* found = crossings.ItemAt(i); i++) {
		RengaCrossing* crossing = new(std::nothrow) RengaCrossing;
		if (crossing == NULL || !state.crossingsOwned.AddItem(crossing)) {
			delete crossing;
			throw std::bad_alloc();
		}
		if (!state.crossings.AddItem(crossing))
			throw std::bad_alloc();

		const BPackageInfo& foreign = *found->foreign->info;
		BSolverPackage* foreignPackage
			= activatedPackages.ItemAt(activated.IndexOf(found->foreign));
		crossing->foreignPackage = foreignPackage;
		crossing->foreignName = foreign.Name();
		crossing->foreignVersion = foreign.Version().ToString();
		if (foreignPackage != NULL) {
			crossing->foreignOrigin = RengaOrigin(foreignPackage);
			BSolverRepository* source = foreignPackage->Repository();
			if (dynamic_cast<RemoteRepository*>(source) != NULL)
				crossing->foreignSource << "repository " << source->Name();
			else if (dynamic_cast<MiscLocalRepository*>(source) != NULL)
				crossing->foreignSource = "local file";
			else
				crossing->foreignSource = "installed";
		}
		crossing->location = repository.Location();
		crossing->rule = found->rule;
		if (found->renga != NULL) {
			const BPackageInfo& renga = *found->renga->info;
			crossing->rengaName = renga.Name();
			crossing->rengaVersion = renga.Version().ToString();
			crossing->rengaOrigin = RengaBoundary::Origin(renga, BString());
		} else
			crossing->rengaName = foreign.Name();
		crossing->confirmationPair = RengaBoundary::ConfirmationPair(*found);
		crossing->allowed = !state.guardEnabled
			|| _IsRengaOverridden(crossing->rengaName);

		if (crossing->allowed)
			continue;
		refused << "  " << crossing->ToString() << "\n";
		if (!overrideNames.HasString(crossing->rengaName))
			overrideNames.Add(crossing->rengaName);
		pairs.Add(crossing->confirmationPair);
	}

	if (refused.IsEmpty())
		return;

	// what was hidden and matters, before the plan is refused
	_ReportHiddenForeignCandidates(false);

	BString message;
	message << "Renga's packages are kept: this change would replace or "
		"shadow them with packages from other sources (in "
		<< location_name(location) << "):\n" << refused
		<< "Nothing was changed.";
	throw BPackageBoundaryException(message, overrideNames, pairs);
}


// #pragma mark - HiddenForeignCandidate


BPackageManager::HiddenForeignCandidate::HiddenForeignCandidate()
	:
	package(NULL),
	rule(0),
	reported(false)
{
}


BPackageManager::HiddenForeignCandidate::~HiddenForeignCandidate()
{
	delete package;
}


BString
BPackageManager::HiddenForeignCandidate::ToString() const
{
	BString text("kept ");
	if (rengaVersion.IsEmpty()) {
		text << rengaName << " (a system package of this Renga image, "
			"changed only by a new image)";
	} else {
		text << rengaName << "-" << rengaVersion << " (" << rengaOrigin
			<< ")";
	}
	text << "; " << repositoryName << " (" << origin << ") offers "
		<< package->Info().Name() << "-"
		<< package->Info().Version().ToString() << ", not taken";
	if (rule == RengaBoundary::RULE_SHADOW)
		text << " (it would be found first)";
	else if (rule == RengaBoundary::RULE_REPLACED_UNDER_OTHER_NAME)
		text << " (it replaces or conflicts with it)";
	return text;
}


// #pragma mark - RengaCrossing


BPackageManager::RengaCrossing::RengaCrossing()
	:
	foreignPackage(NULL),
	location(B_PACKAGE_INSTALLATION_LOCATION_SYSTEM),
	rule(0),
	allowed(false)
{
}


BString
BPackageManager::RengaCrossing::ToString() const
{
	BString text;
	if (rengaVersion.IsEmpty())
		text << "system:" << rengaName << " (Renga image)";
	else {
		text << rengaName << "-" << rengaVersion << " (" << rengaOrigin
			<< ")";
	}
	text << " -> " << foreignName << "-" << foreignVersion << " from "
		<< foreignSource << " (" << foreignOrigin << "): "
		<< crossing_reason(rule);
	return text;
}


// #pragma mark - RemoteRepository


BPackageManager::RemoteRepository::RemoteRepository(
	const BRepositoryConfig& config)
	:
	BSolverRepository(),
	fConfig(config)
{
}


const BRepositoryConfig&
BPackageManager::RemoteRepository::Config() const
{
	return fConfig;
}


// #pragma mark - LocalRepository


BPackageManager::LocalRepository::LocalRepository()
	:
	BSolverRepository()
{
}


BPackageManager::LocalRepository::LocalRepository(const BString& name)
	:
	BSolverRepository(name)
{
}


// #pragma mark - MiscLocalRepository


BPackageManager::MiscLocalRepository::MiscLocalRepository()
	:
	LocalRepository("local"),
	fPackagePaths()
{
	SetPriority(-127);
}


BSolverPackage*
BPackageManager::MiscLocalRepository::AddLocalPackage(const char* fileName)
{
	BSolverPackage* package;
	BRepositoryBuilder(*this).AddPackage(fileName, &package);

	fPackagePaths[package] = fileName;

	return package;
}


void
BPackageManager::MiscLocalRepository::GetPackagePath(BSolverPackage* package,
	BPath& _path)
{
	PackagePathMap::const_iterator it = fPackagePaths.find(package);
	if (it == fPackagePaths.end()) {
		DIE("Package %s not in local repository",
			package->VersionedName().String());
	}

	status_t error = _path.SetTo(it->second.c_str());
	if (error != B_OK)
		DIE(error, "Failed to init package path %s", it->second.c_str());
}


// #pragma mark - InstalledRepository


BPackageManager::InstalledRepository::InstalledRepository(const char* name,
	BPackageInstallationLocation location, int32 priority)
	:
	LocalRepository(),
	fDisabledPackages(10),
	fPackagesToActivate(),
	fPackagesToDeactivate(),
	fInitialName(name),
	fLocation(location),
	fInitialPriority(priority)
{
}


void
BPackageManager::InstalledRepository::GetPackagePath(BSolverPackage* package,
	BPath& _path)
{
	directory_which packagesWhich;
	switch (fLocation) {
		case B_PACKAGE_INSTALLATION_LOCATION_SYSTEM:
			packagesWhich = B_SYSTEM_PACKAGES_DIRECTORY;
			break;
		case B_PACKAGE_INSTALLATION_LOCATION_HOME:
			packagesWhich = B_USER_PACKAGES_DIRECTORY;
			break;
		default:
			DIE("Don't know packages directory path for installation location "
				"\"%s\"", Name().String());
	}

	BString fileName(package->Info().FileName());
	status_t error = find_directory(packagesWhich, &_path);
	if (error != B_OK || (error = _path.Append(fileName)) != B_OK) {
		DIE(error, "Failed to get path of package file \"%s\" in installation "
			"location \"%s\"", fileName.String(), Name().String());
	}
}


void
BPackageManager::InstalledRepository::DisablePackage(BSolverPackage* package)
{
	if (fDisabledPackages.HasItem(package))
		DIE("Package %s already disabled", package->VersionedName().String());

	if (package->Repository() != this) {
		DIE("Package %s not in repository %s",
			package->VersionedName().String(), Name().String());
	}

	// move to disabled list
	if (!fDisabledPackages.AddItem(package))
		throw std::bad_alloc();

	RemovePackage(package);
}


bool
BPackageManager::InstalledRepository::EnablePackage(BSolverPackage* package)
{
	return fDisabledPackages.RemoveItem(package);
}


bool
BPackageManager::InstalledRepository::HasChanges() const
{
	return !fPackagesToActivate.IsEmpty() || !fPackagesToDeactivate.IsEmpty();
}


void
BPackageManager::InstalledRepository::ApplyChanges()
{
	// disable packages to deactivate
	for (int32 i = 0; BSolverPackage* package = fPackagesToDeactivate.ItemAt(i);
		i++) {
		if (!fDisabledPackages.HasItem(package))
			DisablePackage(package);
	}

	// add packages to activate
	for (int32 i = 0; BSolverPackage* package = fPackagesToActivate.ItemAt(i);
		i++) {
		status_t error = AddPackage(package->Info());
		if (error != B_OK) {
			DIE(error, "Failed to add package %s to %s repository",
				package->Name().String(), Name().String());
		}
	}
}


// #pragma mark - Transaction


BPackageManager::Transaction::Transaction(InstalledRepository& repository)
	:
	fRepository(repository),
	fTransaction(),
	fTransactionDirectory()
{
}


BPackageManager::Transaction::~Transaction()
{
}


// #pragma mark - InstallationInterface


BPackageManager::InstallationInterface::~InstallationInterface()
{
}


void
BPackageManager::InstallationInterface::ResultComputed(
	InstalledRepository& repository)
{
}


// #pragma mark - ClientInstallationInterface


BPackageManager::ClientInstallationInterface::ClientInstallationInterface()
	:
	fDaemonClient()
{
}


BPackageManager::ClientInstallationInterface::~ClientInstallationInterface()
{
}


void
BPackageManager::ClientInstallationInterface::InitInstalledRepository(
	InstalledRepository& repository)
{
	const char* name = repository.InitialName();
	BRepositoryBuilder(repository, name)
		.AddPackages(repository.Location(), name);
}


status_t
BPackageManager::ClientInstallationInterface::PrepareTransaction(
	Transaction& transaction)
{
	return fDaemonClient.CreateTransaction(transaction.Repository().Location(),
		transaction.ActivationTransaction(),
		transaction.TransactionDirectory());
}


status_t
BPackageManager::ClientInstallationInterface::CommitTransaction(
	Transaction& transaction, BCommitTransactionResult& _result)
{
	return fDaemonClient.CommitTransaction(transaction.ActivationTransaction(),
		_result);
}


// #pragma mark - UserInteractionHandler


BPackageManager::UserInteractionHandler::~UserInteractionHandler()
{
}


void
BPackageManager::UserInteractionHandler::HandleProblems()
{
	throw BAbortedByUserException();
}


void
BPackageManager::UserInteractionHandler::ConfirmChanges(bool fromMostSpecific)
{
	throw BAbortedByUserException();
}


void
BPackageManager::UserInteractionHandler::Warn(status_t error,
	const char* format, ...)
{
}


void
BPackageManager::UserInteractionHandler::ProgressPackageDownloadStarted(
	const char* packageName)
{
}


void
BPackageManager::UserInteractionHandler::ProgressPackageDownloadActive(
	const char* packageName, float completionPercentage, off_t bytes,
	off_t totalBytes)
{
}


void
BPackageManager::UserInteractionHandler::ProgressPackageDownloadComplete(
	const char* packageName)
{
}


void
BPackageManager::UserInteractionHandler::ProgressPackageChecksumStarted(
	const char* title)
{
}


void
BPackageManager::UserInteractionHandler::ProgressPackageChecksumComplete(
	const char* title)
{
}


void
BPackageManager::UserInteractionHandler::ProgressStartApplyingChanges(
	InstalledRepository& repository)
{
}


void
BPackageManager::UserInteractionHandler::ProgressTransactionCommitted(
	InstalledRepository& repository, const BCommitTransactionResult& result)
{
}


void
BPackageManager::UserInteractionHandler::ProgressApplyingChangesDone(
	InstalledRepository& repository)
{
}


void
BPackageManager::UserInteractionHandler::ReportHiddenForeignCandidates(
	const HiddenForeignCandidateList& candidates)
{
}


}	// namespace BPrivate

}	// namespace BManager

}	// namespace BPackageKit

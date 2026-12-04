/*
 * Copyright 2013-2026, Haiku, Inc. All Rights Reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Ingo Weinhold <ingo_weinhold@gmx.de>
 * 		Stephan Aßmus <superstippi@gmx.de>
 * 		Rene Gollent <rene@gollent.com>
 *		Julian Harnath <julian.harnath@rwth-aachen.de>
 *		Andrew Lindesay <apl@lindesay.co.nz>
 *
 * Note that this file has been re-factored from `PackageManager.cpp` and
 * authors have been carried across in 2021.
 */


#include "InstallPackageProcess.h"

#include <algorithm>

#include <AutoDeleter.h>
#include <AutoLocker.h>
#include <Catalog.h>
#include <StringForSize.h>

#include <package/hpkg/NoErrorOutput.h>
#include <package/hpkg/PackageContentHandler.h>
#include <package/hpkg/PackageEntry.h>
#include <package/hpkg/PackageEntryAttribute.h>
#include <package/hpkg/PackageReader.h>
#include <package/PackageInfoSet.h>
#include <package/PackageRoster.h>
#include <package/manager/Exceptions.h>
#include <package/manager/RengaBoundary.h>
#include <package/solver/Solver.h>
#include <package/solver/SolverPackage.h>

#include "AppUtils.h"
#include "HaikuDepotConstants.h"
#include "Logger.h"
#include "Model.h"
#include "PackageKitUtils.h"
#include "PackageManager.h"
#include "RengaBoundaryChoices.h"
#include "PackageUtils.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "InstallPackageProcess"

using namespace BPackageKit;
using namespace BPackageKit::BPrivate;
using namespace BPackageKit::BManager::BPrivate;

using BPackageKit::BSolver;
using BPackageKit::BSolverPackage;
using BPackageKit::BSolverRepository;
using BPackageKit::BHPKG::BNoErrorOutput;
using BPackageKit::BHPKG::BPackageContentHandler;
using BPackageKit::BHPKG::BPackageEntry;
using BPackageKit::BHPKG::BPackageEntryAttribute;
using BPackageKit::BHPKG::BPackageInfoAttributeValue;
using BPackageKit::BHPKG::BPackageReader;


InstallPackageProcess::InstallPackageProcess(const BString& packageName, Model* model)
	:
	AbstractPackageProcess(packageName, model),
	fInstallingPackageNames(),
	fInstallingPackageBytes()
{
}


InstallPackageProcess::~InstallPackageProcess()
{
}


const char*
InstallPackageProcess::Name() const
{
	return "InstallPackageProcess";
}


const BString
InstallPackageProcess::Description()
{
	return _DeriveDescription();
}


float
InstallPackageProcess::Progress()
{
	if (ProcessState() == PROCESS_RUNNING && !_InstallingPackagesIsEmpty()) {
		std::vector<PackageInfoRef> packages = _FindPackagesByNames(_InstallingPackageNames());
		off_t totalSize = _TotalSizeIfKnown(packages);

		// If all packages' sizes are present then do a weighted progress based on the sizes. If
		// not then return a non-weighted result.

		if (totalSize <= 0)
			return _DerivedAverageDownloadProgress(packages);

		return static_cast<float>(_DownloadedSize()) / static_cast<float>(totalSize);
	}
	return kProgressIndeterminate;
}


status_t
InstallPackageProcess::RunInternal()
{
	// TODO: allow configuring the installation location

	PackageInfoRef package = FindPackageByName(fPackageName);
	PackageState state = PackageUtils::State(package);

	if (state != NONE && state != UNINSTALLED) {
		HDERROR("the package [%s] cannot be installed because it currently has state [%s]",
			fPackageName.String(), PackageUtils::StateToString(state));
		return B_BAD_VALUE;
	}

	SetPackageState(fPackageName, PENDING);

	BString packageName = fPackageName;
	PackageLocalInfoRef localInfo = package->LocalInfo();

	if (localInfo.IsSet() && localInfo->IsLocalFile())
		packageName = localInfo->LocalFilePath();

	const char* packageNameString = packageName.String();

	// Renga (M-4 PR 5/6, docs/design/renga-package-boundary.md, section
	// 3): the preflight, in this thread (PR 6): if libpackage hides the
	// package being installed, ask first; "Install anyway" allows exactly
	// the pairs it showed (Renga file -> this build), and ConfirmChanges
	// refuses a plan that would confirm any other pair (the repository
	// changed meanwhile). A refused plan is asked about once and rerun
	// with the union of the names and of the pairs. A new PackageManager
	// per attempt, so its Init() reads the switch for each transaction.
	BStringList rengaOverride;
	BStringList rengaShownPairs;
	bool canceled = false;
	bool refreshed = false;
	_RengaPreflight(package, rengaOverride, rengaShownPairs, canceled,
		refreshed);
	if (canceled) {
		_SetInstallingPackagesState(NONE, true);
		SetPackageState(fPackageName, state);
		RengaBoundaryChoices::RecordDone();
		return B_OK;
	}
	bool rengaRerun = !rengaOverride.IsEmpty();
		// PR #97 review: with names allowed, only the shown pairs are
		// confirmed, also when no pair could be built (then none is)

	for (int32 attempt = 0; attempt < 2; attempt++) {
		PackageManager* packageManager = new(std::nothrow)
			PackageManager(static_cast<BPackageInstallationLocation>(InstallLocation()));
		ObjectDeleter<PackageManager> packageManagerDeleter(packageManager);
		if (packageManager == NULL)
			return B_NO_MEMORY;

		if (!rengaOverride.IsEmpty())
			packageManager->SetRengaBoundaryOverride(rengaOverride);
		if (rengaRerun)
			packageManager->SetRengaShownPairs(rengaShownPairs);

		try {
			packageManager->Init(BPackageManager::B_ADD_INSTALLED_REPOSITORIES
				| BPackageManager::B_ADD_REMOTE_REPOSITORIES
				| (attempt == 0 && !refreshed
					? BPackageManager::B_REFRESH_REPOSITORIES : 0));
				// the preflight refreshed them, unless it failed

			packageManager->SetCurrentActionPackage(package, true);
			packageManager->AddProgressListener(this);

			packageManager->Install(&packageNameString, 1);
		} catch (BPackageBoundaryException& ex) {
			HDINFO("renga boundary: %s", ex.Message().String());
			if (attempt == 0 && !ex.OverrideNames().IsEmpty()) {
				BString text(ex.Message());
				text << "\n\n" << B_TRANSLATE("Replace these Renga packages "
					"anyway? A restore point is made first.");
				if (RengaBoundaryChoices::Ask(B_TRANSLATE("Renga packages"),
						text, B_TRANSLATE("Replace anyway"))) {
					// PR #95 review: what the preflight's "Install anyway"
					// allowed stays allowed; the rerun confirms the pairs
					// shown here and those already allowed on this attempt
					const BStringList& names = ex.OverrideNames();
					for (int32 i = 0; i < names.CountStrings(); i++) {
						if (!rengaOverride.HasString(names.StringAt(i)))
							rengaOverride.Add(names.StringAt(i));
					}
					rengaShownPairs = ex.ConfirmationPairs();
					BStringList allowed = packageManager->RengaConfirmations();
					for (int32 i = 0; i < allowed.CountStrings(); i++) {
						if (!rengaShownPairs.HasString(allowed.StringAt(i)))
							rengaShownPairs.Add(allowed.StringAt(i));
					}
					rengaRerun = true;
					packageManager->RemoveProgressListener(this);
					continue;
				}
			} else {
				RengaBoundaryChoices::RecordError(ex.Message());
				AppUtils::NotifySimpleError(SimpleAlert(
					B_TRANSLATE("Install failure"), ex.Message(),
					B_STOP_ALERT));
			}
			_SetInstallingPackagesState(NONE, true);
			SetPackageState(fPackageName, state);
			RengaBoundaryChoices::RecordDone();
			return B_OK;
		} catch (BFatalErrorException& ex) {
			BString logExStr = PackageKitUtils::ExceptionToLogString(&ex);
			HDERROR(logExStr.String());

			AppUtils::NotifySimpleError(SimpleAlert(B_TRANSLATE("Install failure"),
				PackageKitUtils::ExceptionToAlertString(&ex), B_STOP_ALERT));

			_SetInstallingPackagesState(NONE, true);
			SetPackageState(fPackageName, state);
			RengaBoundaryChoices::RecordDone();

			return ex.Error();
		} catch (BAbortedByUserException& ex) {
			HDINFO("Installation of package %s is aborted by user: %s", packageNameString,
				ex.Message().String());
			_SetInstallingPackagesState(NONE, true);
			SetPackageState(fPackageName, state);
			RengaBoundaryChoices::RecordDone();
			return B_OK;
		} catch (BNothingToDoException& ex) {
			HDINFO("Nothing to do while installing package %s: %s", packageNameString,
				ex.Message().String());
			_SetInstallingPackagesState(NONE, true);
			SetPackageState(fPackageName, state);
			RengaBoundaryChoices::RecordDone();
			return B_OK;
		} catch (BException& ex) {
			HDERROR("Exception occurred while installing package %s: %s", packageNameString,
				ex.Message().String());
			_SetInstallingPackagesState(NONE, true);
			SetPackageState(fPackageName, state);
			RengaBoundaryChoices::RecordDone();
			return B_ERROR;
		}

		packageManager->RemoveProgressListener(this);
		break;
	}

	_SetInstallingPackagesState(ACTIVATED);
	RengaBoundaryChoices::RecordDone();

	return B_OK;
}


/*!	Renga (M-4 PR 6): the boundary preflight. Refreshes the repositories,
	and while libpackage hides \a package for a Renga package not yet
	allowed, allows that one and looks again; then asks once. On "Install
	anyway" \a _names holds the Renga names and \a _pairs the exact pairs
	("<renga file> -> <this build's file>"), which the install confirms
	and nothing else; on Cancel \a _canceled is set.
*/
void
InstallPackageProcess::_RengaPreflight(const PackageInfoRef& package,
	BStringList& _names, BStringList& _pairs, bool& _canceled,
	bool& _refreshed)
{
	using BPackageKit::BPrivate::RengaBoundary;

	_canceled = false;
	_refreshed = false;
	BStringList names;
	BStringList pairs;
	BString lines;
	try {
		for (int32 round = 0; round < 8; round++) {
			PackageManager manager(
				static_cast<BPackageInstallationLocation>(InstallLocation()));
			if (!names.IsEmpty())
				manager.SetRengaBoundaryOverride(names);
			manager.Init(BPackageManager::B_ADD_INSTALLED_REPOSITORIES
				| BPackageManager::B_ADD_REMOTE_REPOSITORIES
				| (round == 0 ? BPackageManager::B_REFRESH_REPOSITORIES : 0));
			_refreshed = true;
			bool found = false;
			const BPackageManager::HiddenForeignCandidateList& hidden
				= manager.HiddenForeignCandidates();
			for (int32 i = 0; const BPackageManager::HiddenForeignCandidate*
					candidate = hidden.ItemAt(i); i++) {
				if (candidate->package == NULL
					|| candidate->package->Name() != package->Name()
					|| names.HasString(candidate->rengaName)) {
					continue;
				}
				BString foreignFile
					= candidate->package->Info().CanonicalFileName();
				BString pair;
				if (candidate->rule == RengaBoundary::RULE_LISTED_SYSTEM_NAME
					|| candidate->rengaVersion.IsEmpty()) {
					// the name RengaBoundary::ConfirmationPair() uses: the
					// foreign package's own (PR #97 review)
					pair = RengaBoundary::SystemNameConfirmationPair(
						candidate->package->Info().Name(), foreignFile);
				} else {
					BString rengaFile = _RengaFileName(manager,
						candidate->rengaName, candidate->rengaVersion);
					if (!rengaFile.IsEmpty()) {
						pair = RengaBoundary::ConfirmationPair(rengaFile,
							foreignFile);
					}
				}
				names.Add(candidate->rengaName);
				if (!pair.IsEmpty() && !pairs.HasString(pair))
					pairs.Add(pair);
				lines << "  " << candidate->ToString() << "\n";
				found = true;
			}
			if (!found)
				break;
		}
	} catch (BException& ex) {
		HDERROR("renga boundary preflight for [%s] failed: %s",
			package->Name().String(), ex.Message().String());
		_refreshed = false;
		return;
			// the install refreshes and refuses what it must
	}
	if (names.IsEmpty())
		return;

	BString text(B_TRANSLATE("Installing %PackageName% would replace or "
		"shadow Renga's own packages:"));
	text.ReplaceAll("%PackageName%", package->Name());
	text << "\n\n" << lines << "\n" << B_TRANSLATE("Install it anyway? Each "
		"replacement is shown before anything changes, and a restore point "
		"is made first.");
	if (!RengaBoundaryChoices::Ask(B_TRANSLATE("Renga packages"), text,
			B_TRANSLATE("Install anyway"))) {
		HDINFO("renga boundary: the install of [%s] is canceled",
			package->Name().String());
		_canceled = true;
		return;
	}
	_names = names;
	_pairs = pairs;
}


/*!	Renga (PR #97 review): the file name of the Renga package \a name at
	\a version, as the confirmation pairs name it: from the manager's
	installed packages, else from the packages active in any location
	(BPackageRoster), which also covers a Renga package outside the target
	location. Empty if none matches.
*/
/*static*/ BString
InstallPackageProcess::_RengaFileName(PackageManager& manager,
	const BString& name, const BString& version)
{
	BObjectList<BSolverPackage> installed;
	if (manager.Solver()->FindPackages(name,
			BSolver::B_FIND_IN_NAME | BSolver::B_FIND_INSTALLED_ONLY,
			installed) == B_OK) {
		for (int32 i = 0; BSolverPackage* renga = installed.ItemAt(i); i++) {
			if (renga->Name() == name
				&& renga->Info().Version().ToString() == version) {
				return renga->Info().CanonicalFileName();
			}
		}
	}
	BPackageInstallationLocation locations[] = {
		B_PACKAGE_INSTALLATION_LOCATION_SYSTEM,
		B_PACKAGE_INSTALLATION_LOCATION_HOME };
	for (size_t i = 0; i < sizeof(locations) / sizeof(locations[0]); i++) {
		BPackageInfoSet packages;
		if (BPackageRoster().GetActivePackages(locations[i], packages)
				!= B_OK) {
			continue;
		}
		BPackageInfoSet::Iterator it = packages.GetIterator();
		while (const BPackageInfo* info = it.Next()) {
			if (info->Name() == name
				&& info->Version().ToString() == version) {
				return info->CanonicalFileName();
			}
		}
	}
	return BString();
}


// #pragma mark - DownloadProgressListener


void
InstallPackageProcess::DownloadProgressChanged(const char* packageName, float progress, off_t bytes,
	off_t totalBytes)
{

	if (!_ShouldProcessProgress() && progress != 1.0)
		return;

	BString simplePackageName;

	if (_DeriveSimplePackageName(packageName, simplePackageName) != B_OK) {
		HDERROR("malformed canonical package name [%s]", packageName);
		return;
	}

	_SetPackageBytes(simplePackageName, bytes);

	PackageInfoRef package = FindPackageByName(simplePackageName);

	if (package.IsSet()) {
		PackageLocalInfoBuilder localInfoBuilder = PackageLocalInfoBuilder(package->LocalInfo())
													   .WithDownloadProgress(progress)
													   .WithState(DOWNLOADING);

		if (totalBytes > 0)
			localInfoBuilder.WithSize(totalBytes);

		PackageInfoRef updatedPackage
			= PackageInfoBuilder(package).WithLocalInfo(localInfoBuilder.BuildRef()).BuildRef();

		fModel->AddPackage(updatedPackage);

		HDTRACE("package [%s]; write progress %f", simplePackageName.String(), progress);

		_NotifyChanged();
	} else {
		HDERROR("unable to find package [%s]", packageName);
	}
}


void
InstallPackageProcess::DownloadProgressComplete(const char* packageName)
{
	BString simplePackageName;

	if (_DeriveSimplePackageName(packageName, simplePackageName) != B_OK) {
		HDERROR("malformed canonical package name [%s]", packageName);
		return;
	}

	PackageInfoRef package = FindPackageByName(simplePackageName);

	if (package.IsSet()) {
		PackageLocalInfoBuilder localInfoBuilder = PackageLocalInfoBuilder(package->LocalInfo())
													   .WithDownloadProgress(1.0f)
													   .WithState(DOWNLOADING);

		PackageInfoRef updatedPackage
			= PackageInfoBuilder(package).WithLocalInfo(localInfoBuilder.BuildRef()).BuildRef();

		fModel->AddPackage(updatedPackage);

		HDTRACE("package [%s]; write progress completed", simplePackageName.String());

		_NotifyChanged();
	} else {
		HDERROR("unable to find package [%s]", packageName);
	}
}


void
InstallPackageProcess::ConfirmedChanges(BPackageManager::InstalledRepository& repository)
{
	BPackageManager::InstalledRepository::PackageList& activationList
		= repository.PackagesToActivate();

	BSolverPackage* package = NULL;
	for (int32 i = 0; (package = activationList.ItemAt(i)); i++) {
		BString packageName = package->Info().Name();
		SetPackageState(packageName, PENDING);
		_AddInstallingPackageName(packageName);
			// this will also included the main package again in it.
	}

	_NotifyChanged();
}


/*!	Sets the state for all of the packages that are to be installed.
 *	\param ignoreMainPackage can be provided as true to skip setting the state of the main package.
 */
void
InstallPackageProcess::_SetInstallingPackagesState(PackageState state, bool ignoreMainPackage)
{
	std::set<BString> packageNames = _InstallingPackageNames();
	std::set<BString>::const_iterator it;
	for (it = packageNames.begin(); it != packageNames.end(); ++it) {
		BString packageName = *it;

		if (!ignoreMainPackage || packageName != fPackageName) {
			HDTRACE("will set state for installing package [%s] to [%s] state",
				packageName.String(), PackageUtils::StateToString(state));
			SetPackageState(packageName, state);
		} else {
			HDTRACE("ignoring main package [%s] when setting state [%s]", packageName.String(),
				PackageUtils::StateToString(state));
		}
	}
}


/*!	This method will extract the plain package name from the canonical
 */

// TODO (andponlin) should we be using PackageKit mechanisms for this?
/*static*/ status_t
InstallPackageProcess::_DeriveSimplePackageName(const BString& canonicalForm,
	BString& simplePackageName)
{
	int32 hypenIndex = canonicalForm.FindFirst('-');
	if (hypenIndex <= 0)
		return B_BAD_DATA;
	simplePackageName.SetTo(canonicalForm);
	simplePackageName.Truncate(hypenIndex);
	return B_OK;
}


/*static*/ float
InstallPackageProcess::_DerivedAverageDownloadProgress(const std::vector<PackageInfoRef>& packages)
{
	float sum = 0.0f;
	std::vector<PackageInfoRef>::const_iterator it;

	for (it = packages.begin(); it != packages.end(); ++it) {
		const PackageInfoRef package = *it;
		sum += _DerivedDownloadProgress(package);
	}

	return sum / static_cast<float>(packages.size());
}


/*static*/ float
InstallPackageProcess::_DerivedDownloadProgress(PackageInfoRef package)
{
	if (!package.IsSet())
		return 0.0f;

	PackageLocalInfoRef localInfo = package->LocalInfo();

	if (!localInfo.IsSet())
		return 0.0f;

	switch (localInfo->State()) {
		case DOWNLOADING:
			return localInfo->DownloadProgress();
		case INSTALLED:
		case ACTIVATED:
			return 1.0f;
		default:
			return 0.0f;
	}
}


void
InstallPackageProcess::_SetPackageBytes(const BString& packageName, off_t value)
{
	AutoLocker<BLocker> locker(fLock);
	fInstallingPackageBytes[packageName] = value;
}


bool
InstallPackageProcess::_InstallingPackagesIsEmpty()
{
	AutoLocker<BLocker> locker(fLock);
	return fInstallingPackageNames.empty();
}


void
InstallPackageProcess::_AddInstallingPackageName(const BString& packageName)
{
	AutoLocker<BLocker> locker(fLock);
	fInstallingPackageNames.insert(packageName);
}


std::set<BString>
InstallPackageProcess::_InstallingPackageNames()
{
	AutoLocker<BLocker> locker(fLock);
	return fInstallingPackageNames;
		// returns a copy.
}


std::vector<PackageInfoRef>
InstallPackageProcess::_FindPackagesByNames(const std::set<BString>& packageNames) const
{
	std::vector<PackageInfoRef> packages;
	std::set<BString>::const_iterator it;
	for (it = packageNames.begin(); it != packageNames.end(); ++it) {
		BString packageName = *it;
		packages.push_back(FindPackageByName(packageName));
	}
	return packages;
}


/*!	Returns the total size of all the packages. If any of the packages do not
 *	have a size then it will return 0.
 */
/*static*/ off_t
InstallPackageProcess::_TotalSizeIfKnown(const std::vector<PackageInfoRef>& packages)
{
	off_t result = 0;
	std::vector<PackageInfoRef>::const_iterator it;
	for (it = packages.begin(); it != packages.end(); ++it) {
		PackageInfoRef package = *it;
		off_t packageSize = PackageUtils::Size(package);
		if (packageSize <= 0)
			return 0;
		result += packageSize;
	}
	return result;
}


off_t
InstallPackageProcess::_DownloadedSize()
{
	AutoLocker<BLocker> locker(fLock);
	off_t result = 0;
	std::set<BString>::const_iterator it;
	for (it = fInstallingPackageNames.begin(); it != fInstallingPackageNames.end(); ++it) {
		BString packageName = *it;
		if (fInstallingPackageBytes.find(packageName) != fInstallingPackageBytes.end())
			result += fInstallingPackageBytes[packageName];
	}
	return result;
}


BString
InstallPackageProcess::_DeriveDescription()
{
	const std::set<BString> packageNames = _InstallingPackageNames();
	off_t downloadedSize = _DownloadedSize();
	BString result;

	if (downloadedSize > 0) {
		if (packageNames.size() > 1) {
			result = B_TRANSLATE(
				"Downloading and installing \"%MainPackageName%\" + %CountOtherPackages% other(s)");
			result.ReplaceAll("%CountOtherPackages%", BString() << (packageNames.size() - 1));
		} else {
			result = B_TRANSLATE("Downloading and installing \"%MainPackageName%\"");
		}

		char buffer[256];
		string_for_size(downloadedSize, buffer, sizeof(buffer));

		result << " (" << buffer;

		off_t totalSize = _TotalSizeIfKnown(_FindPackagesByNames(packageNames));

		if (totalSize > 0) {
			string_for_size(totalSize, buffer, sizeof(buffer));
			result << " / " << buffer;
		}

		result << ")";

	} else {
		result = B_TRANSLATE("Prepare installation for \"%MainPackageName%\"");
	}

	result.ReplaceAll("%MainPackageName%", fPackageName);

	return result;
}

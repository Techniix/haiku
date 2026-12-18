/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "HoldPackageProcess.h"

#include <Catalog.h>
#include <package/manager/Exceptions.h>

#include <AutoDeleter.h>

#include "AppUtils.h"
#include "Logger.h"
#include "PackageKitUtils.h"
#include "PackageManager.h"
#include "PackageUtils.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "HoldPackageProcess"


using namespace BPackageKit;
using namespace BPackageKit::BManager::BPrivate;


HoldPackageProcess::HoldPackageProcess(const BString& packageName,
	Model* model, bool hold)
	:
	AbstractPackageProcess(packageName, model),
	fHold(hold)
{
}


HoldPackageProcess::~HoldPackageProcess()
{
}


const char*
HoldPackageProcess::Name() const
{
	return "HoldPackageProcess";
}


const BString
HoldPackageProcess::Description()
{
	return fHold ? B_TRANSLATE("Keeping the version")
		: B_TRANSLATE("Allowing updates");
}


status_t
HoldPackageProcess::RunInternal()
{
	PackageInfoRef package = FindPackageByName(fPackageName);
	if (!package.IsSet())
		return B_ENTRY_NOT_FOUND;
	PackageState state = PackageUtils::State(package);

	PackageManager* packageManager = new(std::nothrow) PackageManager(
		static_cast<BPackageInstallationLocation>(InstallLocation()));
	if (packageManager == NULL)
		return B_NO_MEMORY;
	ObjectDeleter<PackageManager> packageManagerDeleter(packageManager);

	const char* name = fPackageName.String();
	try {
		packageManager->SetHeld(&name, 1, fHold);
	} catch (BNothingToDoException& ex) {
		// already as asked
	} catch (BFatalErrorException& ex) {
		HDERROR("%s", PackageKitUtils::ExceptionToLogString(&ex).String());
		AppUtils::NotifySimpleError(SimpleAlert(
			fHold ? B_TRANSLATE("Keep this version")
				: B_TRANSLATE("Allow updates"),
			PackageKitUtils::ExceptionToAlertString(&ex), B_STOP_ALERT));
		return ex.Error();
	} catch (BException& ex) {
		HDERROR("hold of %s failed: %s", fPackageName.String(),
			ex.Message().String());
		return B_ERROR;
	}

	// the same state again: the package view rebuilds its action buttons
	SetPackageState(fPackageName, state);
	return B_OK;
}

/*
 * Copyright 2021, Andrew Lindesay <apl@lindesay.co.nz>.
 * All rights reserved. Distributed under the terms of the MIT License.
 */


#include "SettingsWindow.h"

#include <Alert.h>
#include <Button.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <LayoutBuilder.h>
#include <SeparatorView.h>
#include <package/manager/PackageManager.h>
#include <package/manager/RengaBoundary.h>

#include "Logger.h"
#include "Model.h"
#include "ServerHelper.h"
#include "WebAppInterface.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "SettingsWindow"

#define WINDOW_FRAME BRect(0, 0, 500, 280)


enum {
	MSG_APPLY =									'aply',
};


SettingsWindow::SettingsWindow(BWindow* parent, Model* model)
	:
	BWindow(WINDOW_FRAME, B_TRANSLATE("Settings"),
		B_FLOATING_WINDOW_LOOK, B_MODAL_SUBSET_WINDOW_FEEL,
		B_ASYNCHRONOUS_CONTROLS | B_AUTO_UPDATE_SIZE_LIMITS
			| B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_NOT_CLOSABLE ),
	fModel(model)
{
	AddToSubset(parent);
	_InitUiControls();
	_UpdateUiFromModel();

	BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
		.AddGroup(B_VERTICAL, 0)
			.SetInsets(B_USE_WINDOW_SPACING, B_USE_WINDOW_SPACING,
				B_USE_WINDOW_SPACING, B_USE_DEFAULT_SPACING)
			.Add(fCanShareAnonymousUsageDataCheckBox)
			.Add(fRengaGuardCheckBox)
			.Add(fAutoremoveCheckBox)
		.End()
		.Add(new BSeparatorView(B_HORIZONTAL))
			// rule off
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.SetInsets(0, B_USE_DEFAULT_SPACING,
				B_USE_WINDOW_SPACING, B_USE_WINDOW_SPACING)
			.AddGlue()
			.Add(fCancelButton)
			.Add(fApplyButton)
		.End();

	CenterOnScreen();
}


SettingsWindow::~SettingsWindow()
{
}


void
SettingsWindow::_InitUiControls()
{
	fCanShareAnonymousUsageDataCheckBox = new BCheckBox(
		"share anonymous usage data",
		B_TRANSLATE("Share anonymous usage data with HaikuDepotServer"), NULL);

	// Renga (M-4 PR 5, docs/design/renga-package-boundary.md, section 5):
	// the same switch as in the Repositories preference
	fRengaGuardCheckBox = new BCheckBox("rengaGuard",
		B_TRANSLATE("Protect Renga's packages from replacement by other "
			"sources"), NULL);

	// Renga (RenkuOS #241): the same switch pkgman reads
	fAutoremoveCheckBox = new BCheckBox("autoremove",
		B_TRANSLATE("When uninstalling, also remove the dependencies nothing "
			"needs anymore"), NULL);

	fApplyButton = new BButton("apply", B_TRANSLATE("Apply"),
		new BMessage(MSG_APPLY));
	fCancelButton = new BButton("cancel", B_TRANSLATE("Cancel"),
		new BMessage(B_QUIT_REQUESTED));
}


void
SettingsWindow::_UpdateUiFromModel()
{
	fCanShareAnonymousUsageDataCheckBox->SetValue(
		fModel->CanShareAnonymousUsageData() ? 1 : 0);
	fRengaGuardCheckBox->SetValue(
		BPackageKit::BPrivate::RengaBoundary::IsGuardEnabled() ? 1 : 0);
	fAutoremoveCheckBox->SetValue(
		BPackageKit::BManager::BPrivate::BPackageManager
			::IsAutoremoveOnUninstallEnabled() ? 1 : 0);
}


void
SettingsWindow::_UpdateModelFromUi()
{
	fModel->SetCanShareAnonymousUsageData(
		0 != fCanShareAnonymousUsageDataCheckBox->Value());

	using BPackageKit::BManager::BPrivate::BPackageManager;
	bool autoremove = fAutoremoveCheckBox->Value() != 0;
	if (autoremove != BPackageManager::IsAutoremoveOnUninstallEnabled()) {
		status_t error = BPackageManager::SetAutoremoveOnUninstall(autoremove);
		if (error != B_OK) {
			HDERROR("unable to write the autoremove switch: %s",
				strerror(error));
		}
	}

	// Renga (M-4 PR 5): turning the switch off asks first (Cancel is the
	// default); read again for every transaction, so no restart is needed
	using BPackageKit::BPrivate::RengaBoundary;
	bool enabled = fRengaGuardCheckBox->Value() != 0;
	if (enabled == RengaBoundary::IsGuardEnabled())
		return;
	if (!enabled) {
		BAlert* alert = new BAlert(B_TRANSLATE("Protect Renga's packages"),
			B_TRANSLATE("Updates may then replace Renga's packages with "
				"Haiku's or HaikuPorts' builds. A restore point is still "
				"made before each such replacement."),
			B_TRANSLATE("Turn off"), B_TRANSLATE("Cancel"), NULL,
			B_WIDTH_AS_USUAL, B_WARNING_ALERT);
		alert->SetShortcut(1, B_ESCAPE);
		if (alert->Go() != 0)
			return;
	}
	status_t error = RengaBoundary::WriteGuardSetting(enabled);
	if (error != B_OK) {
		HDERROR("unable to write the renga package boundary switch: %s",
			strerror(error));
	}
}


void
SettingsWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case MSG_APPLY:
			_UpdateModelFromUi();
			BMessenger(this).SendMessage(B_QUIT_REQUESTED);
			break;
		default:
			BWindow::MessageReceived(message);
			break;
	}
}

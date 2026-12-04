/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "FlatpakView.h"

#include "FlatpakModel.h"
#include "RenguinView.h"

#include <Button.h>
#include <Catalog.h>
#include <LayoutBuilder.h>
#include <ListItem.h>
#include <ListView.h>
#include <Messenger.h>
#include <OS.h>
#include <ScrollView.h>
#include <StringView.h>
#include <TextControl.h>
#include <TextView.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "FlatpakView"


static const uint32 kMsgSearch = 'fpSe';
static const uint32 kMsgInstall = 'fpIn';
static const uint32 kMsgRemove = 'fpRm';
static const uint32 kMsgAddFlathub = 'fpAF';
static const uint32 kMsgInstalledSelected = 'fpIS';
static const uint32 kMsgResultSelected = 'fpRS';
static const uint32 kMsgFinished = 'fpDn';

enum {
	kOpList = 1,
	kOpSearch,
	kOpInstall,
	kOpRemove,
	kOpPermissions,
	kOpAddFlathub
};


struct flatpak_job {
	BMessenger	target;
	uint32		operation;
	BString		first;
	BString		second;
};


//! The last line of \a text that is not empty (flatpak's error is there)
static BString
last_line(const BString& text)
{
	BString copy(text);
	copy.Trim();
	int32 newline = copy.FindLast('\n');
	if (newline >= 0)
		copy.Remove(0, newline + 1);
	return copy;
}


FlatpakView::FlatpakView()
	:
	BGroupView(B_TRANSLATE("Flatpak"), B_VERTICAL),
	fBusy(false)
{
	fState = new BStringView("flatpakSandbox", "");
	fSearchText = new BTextControl("flatpakSearch", NULL, "",
		new BMessage(kMsgSearch));
	fSearchButton = new BButton("flatpakSearchButton", B_TRANSLATE("Search"),
		new BMessage(kMsgSearch));
	fResults = new BListView("flatpakResults");
	fResults->SetSelectionMessage(new BMessage(kMsgResultSelected));
	fInstall = new BButton("flatpakInstall", B_TRANSLATE("Install"),
		new BMessage(kMsgInstall));
	fInstalled = new BListView("flatpakInstalled");
	fInstalled->SetSelectionMessage(new BMessage(kMsgInstalledSelected));
	fRemove = new BButton("flatpakRemove", B_TRANSLATE("Remove"),
		new BMessage(kMsgRemove));
	fPermissions = new BTextView("flatpakPermissions");
	fPermissions->MakeEditable(false);
	fPermissions->SetWordWrap(true);
	fAddFlathub = new BButton("flatpakAddFlathub",
		B_TRANSLATE("Add Flathub"), new BMessage(kMsgAddFlathub));
	fStatus = new BStringView("flatpakStatus", "");

	BLayoutBuilder::Group<>(this, B_VERTICAL)
		.SetInsets(B_USE_WINDOW_SPACING)
		.Add(fState)
		.AddGroup(B_HORIZONTAL)
			.Add(fSearchText)
			.Add(fSearchButton)
			.Add(fAddFlathub)
		.End()
		.AddGroup(B_HORIZONTAL)
			.AddGroup(B_VERTICAL)
				.Add(new BStringView("flatpakResultsLabel",
					B_TRANSLATE("Found:")))
				.Add(new BScrollView("flatpakResultsScroll", fResults, 0,
					false, true))
				.AddGroup(B_HORIZONTAL)
					.AddGlue()
					.Add(fInstall)
				.End()
			.End()
			.AddGroup(B_VERTICAL)
				.Add(new BStringView("flatpakInstalledLabel",
					B_TRANSLATE("Installed:")))
				.Add(new BScrollView("flatpakInstalledScroll", fInstalled, 0,
					false, true))
				.AddGroup(B_HORIZONTAL)
					.AddGlue()
					.Add(fRemove)
				.End()
			.End()
		.End()
		.Add(new BStringView("flatpakPermissionsLabel",
			B_TRANSLATE("Permissions of the selected application:")))
		.Add(new BScrollView("flatpakPermissionsScroll", fPermissions, 0,
			false, true))
		.Add(fStatus);
}


FlatpakView::~FlatpakView()
{
}


void
FlatpakView::AttachedToWindow()
{
	BGroupView::AttachedToWindow();
	fSearchText->SetTarget(this);
	fSearchButton->SetTarget(this);
	fResults->SetTarget(this);
	fInstall->SetTarget(this);
	fInstalled->SetTarget(this);
	fRemove->SetTarget(this);
	fAddFlathub->SetTarget(this);
	Refresh();
}


void
FlatpakView::Refresh()
{
	_ShowState();
	if (!RenguinFlatpak::Available()) {
		fStatus->SetText(B_TRANSLATE("Flatpak is not in the Linux system "
			"(apk add flatpak)."));
		_SetBusy(false);
		fSearchButton->SetEnabled(false);
		fAddFlathub->SetEnabled(false);
		return;
	}
	_Start(kOpList, NULL);
}


//! Whether Flatpak's programs run, and sandboxed (the permissions enforced)
void
FlatpakView::_ShowState()
{
	if (!RenguinView::SwitchValue("flatpak")) {
		fState->SetText(B_TRANSLATE("Flatpak programs are off (Settings: "
			"\"Run Flatpak programs\")."));
	} else if (RenguinFlatpak::SandboxEnforced()) {
		fState->SetText(B_TRANSLATE("Sandbox on: the permissions below are "
			"enforced (bubblewrap)."));
	} else {
		fState->SetText(B_TRANSLATE("Sandbox off: the permissions below are "
			"not enforced; programs run with your rights."));
	}
}


void
FlatpakView::_SetBusy(bool busy)
{
	fBusy = busy;
	fSearchButton->SetEnabled(!busy);
	fAddFlathub->SetEnabled(!busy);
	fInstall->SetEnabled(!busy && fResults->CurrentSelection() >= 0);
	fRemove->SetEnabled(!busy && fInstalled->CurrentSelection() >= 0);
}


void
FlatpakView::_Start(uint32 operation, const char* first, const char* second)
{
	flatpak_job* job = new flatpak_job;
	job->target = BMessenger(this);
	job->operation = operation;
	job->first = first;
	job->second = second;
	thread_id thread = spawn_thread(_Worker, "flatpak", B_NORMAL_PRIORITY,
		job);
	if (thread < 0) {
		delete job;
		return;
	}
	switch (operation) {
		case kOpList:
			fStatus->SetText(B_TRANSLATE("Reading the installed "
				"applications" B_UTF8_ELLIPSIS));
			break;
		case kOpSearch:
			fStatus->SetText(B_TRANSLATE("Searching" B_UTF8_ELLIPSIS));
			break;
		case kOpInstall:
			fStatus->SetText(B_TRANSLATE("Installing" B_UTF8_ELLIPSIS));
			break;
		case kOpRemove:
			fStatus->SetText(B_TRANSLATE("Removing" B_UTF8_ELLIPSIS));
			break;
		case kOpAddFlathub:
			fStatus->SetText(B_TRANSLATE("Adding Flathub" B_UTF8_ELLIPSIS));
			break;
	}
	_SetBusy(true);
	resume_thread(thread);
}


status_t
FlatpakView::_Worker(void* data)
{
	flatpak_job* job = (flatpak_job*)data;
	BMessage result(kMsgFinished);
	result.AddUInt32("operation", job->operation);
	result.AddString("first", job->first);
	std::vector<RenguinFlatpak::App> apps;
	BString output;
	status_t status = B_ERROR;
	switch (job->operation) {
		case kOpList:
			status = RenguinFlatpak::List(apps, &output);
			break;
		case kOpSearch:
			status = RenguinFlatpak::Search(job->first, apps, &output);
			break;
		case kOpInstall:
			status = RenguinFlatpak::Install(job->second, job->first,
				output);
			break;
		case kOpRemove:
			status = RenguinFlatpak::Remove(job->first, output);
			break;
		case kOpPermissions:
			status = RenguinFlatpak::Permissions(job->first, output);
			break;
		case kOpAddFlathub:
			status = RenguinFlatpak::AddFlathub(NULL, output);
			break;
	}
	result.AddInt32("status", status);
	result.AddString("output", output);
	for (size_t i = 0; i < apps.size(); i++) {
		result.AddString("id", apps[i].id);
		result.AddString("name", apps[i].name);
		result.AddString("origin", apps[i].origin);
	}
	job->target.SendMessage(&result);
	delete job;
	return B_OK;
}


//! The tab's words for a RenguinFlatpak::NotConfined() code
static BString
not_confined_text(const BString& code)
{
	if (code == "wayland")
		return B_TRANSLATE("The Wayland display (Renga's compositor)");
	if (code == "x11")
		return B_TRANSLATE("The X11 display");
	if (code == "pulseaudio")
		return B_TRANSLATE("Sound (Renga's PipeWire and PulseAudio server)");
	if (code == "session-bus")
		return B_TRANSLATE("The whole session bus (Renga's D-Bus bridge)");
	if (code == "system-bus")
		return B_TRANSLATE("The whole system bus");
	if (code == "session-bus-names")
		return B_TRANSLATE("Named services of the session bus, filtered by "
			"xdg-dbus-proxy");
	if (code == "system-bus-names")
		return B_TRANSLATE("Named services of the system bus, filtered by "
			"xdg-dbus-proxy");
	if (code == "devices")
		return B_TRANSLATE("All devices (not yet checked against a list)");
	return code;
}


void
FlatpakView::_Finished(BMessage* message)
{
	uint32 operation = message->GetUInt32("operation", 0);
	status_t status = message->GetInt32("status", B_ERROR);
	BString output = message->GetString("output", "");
	_SetBusy(false);

	if (operation == kOpPermissions) {
		BString text;
		text << (RenguinFlatpak::SandboxEnforced()
			? B_TRANSLATE("Enforced by the sandbox.")
			: B_TRANSLATE("Not enforced: the sandbox is off.")) << "\n\n";
		text << (status == B_OK ? output : last_line(output));
		std::vector<BString> codes;
		if (status == B_OK)
			RenguinFlatpak::NotConfined(output, codes);
		if (!codes.empty()) {
			text << "\n" << B_TRANSLATE("Not confined: these reach Renga's "
				"own servers, which act with your rights for any program and "
				"have not yet been reviewed for sandboxed clients:") << "\n";
		}
		for (size_t i = 0; i < codes.size(); i++)
			text << "  " << not_confined_text(codes[i]) << "\n";
		fPermissions->SetText(text.String());
		fStatus->SetText("");
		return;
	}

	if (operation == kOpList || operation == kOpSearch) {
		BListView* list = operation == kOpList ? fInstalled : fResults;
		std::vector<BString>& ids = operation == kOpList
			? fInstalledIDs : fResultIDs;
		list->MakeEmpty();
		ids.clear();
		if (operation == kOpSearch)
			fResultRemotes.clear();
		const char* id;
		for (int32 i = 0; message->FindString("id", i, &id) == B_OK; i++) {
			BString name = message->GetString("name", i, "");
			BString origin = message->GetString("origin", i, "");
			BString label;
			label << name << " (" << id << ")";
			list->AddItem(new BStringItem(label.String()));
			ids.push_back(id);
			if (operation == kOpSearch) {
				// the remotes column: "flathub" or "flathub,other"
				int32 comma = origin.FindFirst(',');
				if (comma > 0)
					origin.Truncate(comma);
				fResultRemotes.push_back(origin);
			}
		}
		if (status != B_OK)
			fStatus->SetText(last_line(output).String());
		else if (operation == kOpSearch && ids.empty())
			fStatus->SetText(B_TRANSLATE("Nothing found (is a remote such as "
				"Flathub added?)."));
		else
			fStatus->SetText("");
		_SetBusy(false);
		return;
	}

	// install, remove, Flathub: say how it went, then read the list again
	if (status != B_OK)
		fStatus->SetText(last_line(output).String());
	else if (operation == kOpAddFlathub)
		fStatus->SetText(B_TRANSLATE("Flathub is a remote now."));
	else
		fStatus->SetText(B_TRANSLATE("Done."));
	if (operation != kOpAddFlathub)
		_Start(kOpList, NULL);
}


void
FlatpakView::_InstalledSelected()
{
	int32 index = fInstalled->CurrentSelection();
	_SetBusy(fBusy);
	if (index < 0 || (size_t)index >= fInstalledIDs.size()) {
		fPermissions->SetText("");
		return;
	}
	if (!fBusy)
		_Start(kOpPermissions, fInstalledIDs[index].String());
}


void
FlatpakView::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgSearch:
			if (!fBusy && fSearchText->Text()[0] != '\0')
				_Start(kOpSearch, fSearchText->Text());
			break;

		case kMsgInstall:
		{
			int32 index = fResults->CurrentSelection();
			if (fBusy || index < 0 || (size_t)index >= fResultIDs.size())
				break;
			_Start(kOpInstall, fResultIDs[index].String(),
				fResultRemotes[index].String());
			break;
		}

		case kMsgRemove:
		{
			int32 index = fInstalled->CurrentSelection();
			if (fBusy || index < 0 || (size_t)index >= fInstalledIDs.size())
				break;
			_Start(kOpRemove, fInstalledIDs[index].String());
			break;
		}

		case kMsgAddFlathub:
			if (!fBusy)
				_Start(kOpAddFlathub, NULL);
			break;

		case kMsgResultSelected:
			_SetBusy(fBusy);
			break;

		case kMsgInstalledSelected:
			_InstalledSelected();
			break;

		case kMsgFinished:
			_Finished(message);
			break;

		default:
			BGroupView::MessageReceived(message);
			break;
	}
}

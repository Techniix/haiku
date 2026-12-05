/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "FlatpakView.h"

#include "FlatpakModel.h"
#include "RenguinView.h"

#include <Alert.h>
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
	kOpAddFlathub,
	kOpPreview		// review of PR #116, finding 3: before an install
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
	fBusy(false),
	fListPending(false)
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
	if (fBusy) {
		// review of PR #116: an operation is running; the list is read
		// again when it ends
		fListPending = true;
		return;
	}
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
		case kOpPreview:
			fStatus->SetText(B_TRANSLATE("Reading the permissions it asks "
				"for" B_UTF8_ELLIPSIS));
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
	result.AddString("second", job->second);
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
		case kOpPreview:
			status = RenguinFlatpak::Preview(job->second, job->first,
				output);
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


//! The tab's words for a RenguinFlatpak::NotConfined() code, with why
static BString
not_confined_text(BString code)
{
	// a file system grant: "<reason>\t<grant>\t<where it leads>\t<rw|ro>"
	// (review of PR #116, round 3, G: said with where it leads)
	BString grant, leads;
	bool readOnly = false;
	int32 tab = code.FindFirst('\t');
	if (tab > 0) {
		BString rest;
		code.CopyInto(rest, tab + 1, code.Length() - tab - 1);
		code.Truncate(tab);
		int32 second = rest.FindFirst('\t');
		int32 third = second >= 0 ? rest.FindFirst('\t', second + 1) : -1;
		if (second >= 0 && third >= 0) {
			rest.CopyInto(grant, 0, second);
			rest.CopyInto(leads, second + 1, third - second - 1);
			readOnly = strcmp(rest.String() + third + 1, "ro") == 0;
		} else
			grant = rest;
	}
	BString text;
	if (code == "network") {
		text = B_TRANSLATE("Network: one network for all programs; it "
			"reaches every service on this computer's loopback");
	} else if (code == "wayland") {
		text = B_TRANSLATE("The Wayland display: Renga's compositor, which "
			"has not been reviewed for sandboxed clients");
	} else if (code == "x11")
		text = B_TRANSLATE("The X11 display: other windows' input and contents");
	else if (code == "pulseaudio") {
		text = B_TRANSLATE("Sound: Renga's PipeWire and PulseAudio server, "
			"which has not been reviewed for sandboxed clients");
	} else if (code == "session-bus" || code == "system-bus") {
		text = B_TRANSLATE("The whole D-Bus bus: on Renga the session bus is "
			"the system bus too; its services act with your rights");
	} else if (code == "session-bus-names" || code == "system-bus-names") {
		text = B_TRANSLATE("Named D-Bus services (filtered by "
			"xdg-dbus-proxy): Renga's own act with your rights");
	} else if (code == "flatpak-spawn") {
		text = B_TRANSLATE("org.freedesktop.Flatpak: it can start programs "
			"outside the sandbox (flatpak-spawn --host)");
	} else if (code == "devices")
		text = B_TRANSLATE("All devices, disks included (no list checks them)");
	else if (code == "devices-input") {
		text = B_TRANSLATE("Input devices: every key typed, in every "
			"program");
	} else if (code == "home") {
		text = B_TRANSLATE("Your home folder: it holds ~/config, so a program "
			"that can write there can change Renga's settings (also this "
			"sandbox's switch) and what runs at login");
	} else if (code == "home-config") {
		text = B_TRANSLATE("~/config: Renga's settings (also this sandbox's "
			"switch) and what runs at login");
	} else if (code == "host" || code == "boot") {
		text = B_TRANSLATE("Renga's files under /boot: settings, programs, "
			"and your home");
	} else if (code == "host-os" || code == "host-etc") {
		text = B_TRANSLATE("The Linux system's own files (/usr or /etc)");
	} else if (code == "linux-settings") {
		text = B_TRANSLATE("Settings of your unsandboxed Linux programs "
			"(~/.config, the shell's startup files): what they run, such as "
			"Chromium's native messaging hosts, git's hooks and the linux "
			"login shell");
	} else if (code == "cache") {
		text = B_TRANSLATE("Your cache folder (~/.cache), which unsandboxed "
			"programs read back");
	} else if (code == "var") {
		text = B_TRANSLATE("/var: it holds /var/tmp, a link to the shared "
			"/tmp with the real D-Bus bus and Wayland socket");
	} else if (code == "xdg-run" || code == "tmp") {
		text = B_TRANSLATE("The runtime folder (/tmp/xdg-runtime, in the "
			"shared /tmp): the real D-Bus bus and Wayland socket, past "
			"xdg-dbus-proxy");
	} else if (code == "host-root") {
		text = B_TRANSLATE("The whole file system as Linux programs see it");
	} else if (code == "system") {
		text = B_TRANSLATE("Haiku's system files (/system, /packages): "
			"programs, add-ons and the Linux system itself");
	} else if (code == "data") {
		text = B_TRANSLATE("Your Linux programs' data (~/.local/share): "
			"menu entries and what they run");
	} else if (code == "run") {
		text = B_TRANSLATE("/run: sockets of the system's services");
	} else if (code == "linux-system") {
		text = B_TRANSLATE("The Linux system's files");
	} else if (code == "may-change") {
		text = B_TRANSLATE("A safe folder, but it can change before the "
			"sandbox is made (it is inside another writable grant, or not "
			"there yet): a link can take its place");
	} else if (code == "other") {
		text = B_TRANSLATE("Not known to be confined: outside the safe "
			"folders (Desktop, Documents, Downloads, Music, Pictures, Public, "
			"Templates, Videos), or a right the Manager does not know");
	} else if (code == "ipc") {
		text = B_TRANSLATE("Shared System V IPC: other programs' shared "
			"memory and semaphores");
	} else if (code == "ssh-auth") {
		text = B_TRANSLATE("Your SSH agent: it signs in to servers as you");
	} else if (code == "gpg-agent") {
		text = B_TRANSLATE("Your GnuPG agent: it signs and decrypts as you");
	} else if (code == "cups") {
		text = B_TRANSLATE("The printing service");
	} else if (code == "pcsc") {
		text = B_TRANSLATE("Smart cards (PC/SC)");
	} else if (code == "devices-dri") {
		text = B_TRANSLATE("The graphics card (not yet reviewed on Renga)");
	} else if (code == "devices-kvm") {
		text = B_TRANSLATE("Virtual machines (KVM)");
	} else if (code == "devices-shm") {
		text = B_TRANSLATE("The shared /dev/shm of all programs");
	} else if (code == "devices-usb") {
		text = B_TRANSLATE("USB devices");
	} else if (code == "feature-devel") {
		text = B_TRANSLATE("Development: debugging other programs (ptrace) "
			"and more system calls");
	} else if (code == "feature-bluetooth") {
		text = B_TRANSLATE("Bluetooth sockets");
	} else if (code == "feature-canbus") {
		text = B_TRANSLATE("CAN bus sockets");
	} else
		text = code;
	if (!grant.IsEmpty()) {
		text << ": " << grant;
		if (!leads.IsEmpty() && leads != "-" && leads != grant)
			text << " \xE2\x86\x92 " << leads;
	}
	if (readOnly)
		text << " " << B_TRANSLATE("(read-only)");
	return text;
}


//! The permission text with what is not confined said below it
static BString
permissions_text(const BString& permissions, std::vector<BString>& codes,
	const char* appID)
{
	BString text(permissions);
	RenguinFlatpak::NotConfined(permissions, codes, appID);
	if (!codes.empty()) {
		text << "\n" << B_TRANSLATE("Not confined on Renga (the sandbox does "
			"not hold these back):") << "\n";
	}
	for (size_t i = 0; i < codes.size(); i++)
		text << "  " << not_confined_text(codes[i]) << "\n";
	return text;
}


void
FlatpakView::_Finished(BMessage* message)
{
	uint32 operation = message->GetUInt32("operation", 0);
	status_t status = message->GetInt32("status", B_ERROR);
	BString output = message->GetString("output", "");
	_SetBusy(false);

	BString first = message->GetString("first", "");
	if (operation == kOpPermissions) {
		// review of PR #116: only for the application still selected
		int32 index = fInstalled->CurrentSelection();
		if (index >= 0 && (size_t)index < fInstalledIDs.size()
			&& fInstalledIDs[index] == first) {
			BString text;
			text << (RenguinFlatpak::SandboxEnforced()
				? B_TRANSLATE("Enforced by the sandbox.")
				: B_TRANSLATE("Not enforced: the sandbox is off.")) << "\n\n";
			std::vector<BString> codes;
			if (status == B_OK)
				text << permissions_text(output, codes, first.String());
			else
				text << last_line(output);
			fPermissions->SetText(text.String());
		}
		fStatus->SetText("");
		_RunPending();
		return;
	}

	if (operation == kOpPreview) {
		// review of PR #116, finding 3: the permissions before the
		// install; asked about when something is not confined
		if (status != B_OK) {
			fStatus->SetText(last_line(output).String());
			_RunPending();
			return;
		}
		std::vector<BString> codes;
		BString text(B_TRANSLATE("Asked for by the application to install:"));
		text << "\n\n" << permissions_text(output, codes, first.String());
		fPermissions->SetText(text.String());
		if (!codes.empty()) {
			BString question(B_TRANSLATE("%id% asks for permissions the "
				"sandbox does not confine on Renga:"));
			question.ReplaceAll("%id%", first.String());
			question << "\n\n";
			for (size_t i = 0; i < codes.size(); i++)
				question << "\xE2\x80\xA2 " << not_confined_text(codes[i]) << "\n";
			question << "\n" << B_TRANSLATE("Install it only if you trust it.");
			BAlert* alert = new BAlert(B_TRANSLATE("Install"),
				question.String(), B_TRANSLATE("Cancel"),
				B_TRANSLATE("Install"), NULL, B_WIDTH_AS_USUAL,
				B_WARNING_ALERT);
			alert->SetShortcut(0, B_ESCAPE);
			if (alert->Go() != 1) {
				fStatus->SetText(B_TRANSLATE("Not installed."));
				_RunPending();
				return;
			}
		}
		_Start(kOpInstall, first.String(),
			message->GetString("second", ""));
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
		_RunPending();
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
	else
		_RunPending();
}


//! review of PR #116: what was asked for while an operation ran
void
FlatpakView::_RunPending()
{
	if (fBusy)
		return;
	if (fListPending) {
		fListPending = false;
		Refresh();
		return;
	}
	if (!fPendingPermissions.IsEmpty()) {
		BString id = fPendingPermissions;
		fPendingPermissions = "";
		int32 index = fInstalled->CurrentSelection();
		if (index >= 0 && (size_t)index < fInstalledIDs.size()
			&& fInstalledIDs[index] == id) {
			_Start(kOpPermissions, id.String());
		}
	}
}


void
FlatpakView::_InstalledSelected()
{
	int32 index = fInstalled->CurrentSelection();
	_SetBusy(fBusy);
	// review of PR #116: never the last selection's permissions under a
	// new one
	fPermissions->SetText("");
	if (index < 0 || (size_t)index >= fInstalledIDs.size()) {
		fPendingPermissions = "";
		return;
	}
	if (fBusy)
		fPendingPermissions = fInstalledIDs[index];
	else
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
			fInstalled->DeselectAll();
			_Start(kOpPreview, fResultIDs[index].String(),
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

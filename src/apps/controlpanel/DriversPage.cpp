/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */


/*!	"Devices and drivers" with driver choice (docs/design/driver-choice.md
	section 6). The list comes from three sources:
	- the PCI devices (the device manager tree, LinuxKPI Manager's scan);
	- the kernel's bindings: which driver runs a device, its kind and
	  version, and why (libdriverchoice, GetBindings());
	- the driver policy's entries (chosen, disabled) and the manifests,
	  which name the drivers that can run a device (the candidates).
	A device with no binding is "not managed": its driver, if any, does not
	reserve the device (design 6, graphics and some native drivers).
*/


#include "DriversPage.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

#include <Alert.h>
#include <Button.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <ColumnListView.h>
#include <ColumnTypes.h>
#include <ControlLook.h>
#include <Entry.h>
#include <LayoutBuilder.h>
#include <NodeMonitor.h>
#include <Path.h>
#include <Messenger.h>
#include <RadioButton.h>
#include <Roster.h>
#include <ScrollView.h>
#include <SeparatorView.h>
#include <StringView.h>
#include <TextView.h>
#include <Window.h>

#include <DriverChoice.h>

#include "LinuxKPIManage.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "ControlPanel"


using namespace LKPI;


namespace {


static const uint32 kMsgSelection = 'dpSl';
static const uint32 kMsgShowAll = 'dpAl';
static const uint32 kMsgChange = 'dpCh';
static const uint32 kMsgHistory = 'dpHi';
static const uint32 kMsgResetAll = 'dpRA';
static const uint32 kMsgRefresh = 'dpRf';
static const uint32 kMsgSheetUse = 'dsUs';
static const uint32 kMsgSheetDisable = 'dsDi';
static const uint32 kMsgSheetReset = 'dsRe';
static const uint32 kMsgSheetDone = 'dsDn';
static const uint32 kMsgSheetPick = 'dsPk';


enum Light {
	LIGHT_GREEN,	// a driver runs it
	LIGHT_YELLOW,	// fallback, or a switch waits for the next restart
	LIGHT_GREY,		// disabled, or not managed
	LIGHT_RED		// it should have a driver and has none
};


static const char*
light_name(Light light)
{
	switch (light) {
		case LIGHT_GREEN: return "green";
		case LIGHT_YELLOW: return "yellow";
		case LIGHT_GREY: return "grey";
		case LIGHT_RED: return "red";
	}
	return "";
}


struct Candidate {
	std::string		name;		// the name the kernel sees
	std::string		label;		// "LinuxKPI 0.5", "Native"
	std::string		note;
	std::string		testStatus;
	bool			isDefault;
};


struct DeviceRow {
	std::string		location;
	uint16			vendor;
	uint16			device;
	std::string		name;		// the manifest's, the ID database's or the
								// class's (device_name())
	std::string		className;	// "Network controller"
	std::string		driver;		// running now, "" if none
	std::string		kindLabel;
	std::string		why;
	Light			light;
	bool			managed;	// a binding or an entry
	std::string		crashed;	// switched off: "<driver> crashed twice"
	std::vector<Candidate> candidates;
};


//! "LinuxKPI 0.5", "Ported 1.49", "Native"
static std::string
kind_label(const char* kind, const char* version)
{
	std::string label;
	if (strcmp(kind, "linuxkpi") == 0)
		label = "LinuxKPI";
	else if (strcmp(kind, "ported") == 0)
		label = B_TRANSLATE("Ported");
	else
		return B_TRANSLATE("Native");
	if (version != NULL && version[0] != '\0')
		label += std::string(" ") + version;
	return label;
}


static std::string
reason_text(int32 reason, const DriverChoice::DeviceEntry* entry)
{
	switch (reason) {
		case DRIVER_POLICY_REASON_DEFAULT:
			return B_TRANSLATE("Default driver");
		case DRIVER_POLICY_REASON_CHOSEN:
			return B_TRANSLATE("Chosen by you");
		case DRIVER_POLICY_REASON_CHOSEN_MISSING:
			return B_TRANSLATE("Fallback: the chosen driver is not "
				"installed");
		default:
			break;
	}
	if (entry != NULL && !entry->reason.empty())
		return entry->reason;
	return "";
}


//! The short name of a new-style module ("drivers/disk/nvme_disk/..." ->
//! "nvme_disk"), for display.
static std::string
display_name(const std::string& driver)
{
	if (driver.find('/') == std::string::npos)
		return driver;
	size_t end = driver.rfind('/');
	size_t start = driver.rfind('/', end - 1);
	return driver.substr(start == std::string::npos ? 0 : start + 1,
		end - (start == std::string::npos ? 0 : start + 1));
}


/*!	The device's name for people (M-15 item 1): the ID database's vendor
	and device ("Intel 82540EM Gigabit Ethernet Controller"), else the
	vendor and the class ("Red Hat Network controller"), else the class and
	the id ("Other device 1234:11e8"), so two unknown devices differ. A
	driver manifest's name for the id replaces it (collect_rows()).
*/
static std::string
device_name(uint16 vendor, uint16 device, const std::string& className)
{
	std::string name = DriverChoice::DeviceName("pci", vendor, device);
	if (!name.empty())
		return name;
	std::string vendorName = DriverChoice::VendorName("pci", vendor);
	if (!vendorName.empty())
		return vendorName + " " + className;
	char id[16];
	snprintf(id, sizeof(id), " %04x:%04x", vendor, device);
	return className + id;
}


/*!	A read-only paragraph that wraps, on the panel background: the
	sheet's hint and reason, the page's details line.
*/
static BTextView*
wrapped_text(const char* name, const char* text, const BFont* font = NULL)
{
	BTextView* view = new BTextView(name);
	if (font != NULL)
		view->SetFontAndColor(font);
	view->SetText(text);
	view->MakeEditable(false);
	view->MakeSelectable(false);
	view->SetWordWrap(true);
	view->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	view->SetInsets(0, 0, 0, 0);
	return view;
}


static void
collect_rows(std::vector<DeviceRow>& rows)
{
	rows.clear();
	BObjectList<PCIDevice, true> devices;
	ScanPCIDevices(devices);
	DriverCatalog catalog;
	catalog.Load();
	std::vector<driver_policy_binding> bindings;
	DriverChoice::GetBindings(bindings);
	DriverChoice::Policy policy;
	policy.Load();
	bool pendingSwitch = access(DriverChoice::MarkerPath().c_str(), F_OK) == 0;

	for (int32 i = 0; i < devices.CountItems(); i++) {
		const PCIDevice* device = devices.ItemAt(i);
		DeviceRow row;
		row.location = device->location;
		row.vendor = device->vendor;
		row.device = device->device;
		row.className = PCIClassName(device->classBase, device->classSub);
		row.name = device_name(device->vendor, device->device,
			row.className);

		const driver_policy_binding* binding = NULL;
		for (const driver_policy_binding& item : bindings) {
			if (row.location == item.device.location) {
				binding = &item;
				break;
			}
		}
		const DriverChoice::DeviceEntry* entry
			= policy.FindDevice(row.location.c_str());

		// candidates: the running driver, the chosen one, the manifests'
		BObjectList<Driver, false> drivers;
		catalog.FindDriversFor(device->vendor, device->device, drivers);
		if (binding != NULL) {
			Candidate candidate;
			candidate.name = binding->driver;
			candidate.label = kind_label(binding->kind,
				binding->driver_version);
			candidate.isDefault
				= binding->reason == DRIVER_POLICY_REASON_DEFAULT;
			row.candidates.push_back(candidate);
		}
		if (entry != NULL && entry->state == "chosen"
			&& (binding == NULL || entry->driver != binding->driver)) {
			Candidate candidate;
			candidate.name = entry->driver;
			candidate.label = "";
			candidate.isDefault = false;
			row.candidates.push_back(candidate);
		}
		for (int32 d = 0; d < drivers.CountItems(); d++) {
			Driver* driver = drivers.ItemAt(d);
			const DeviceId* id = driver->Matches(device->vendor,
				device->device);
			if (id != NULL && !id->name.IsEmpty())
				row.name = id->name.String();
			auto found = std::find_if(row.candidates.begin(),
				row.candidates.end(), [&](const Candidate& candidate) {
					return candidate.name == driver->name.String();
				});
			Candidate* candidate;
			if (found == row.candidates.end()) {
				row.candidates.push_back(Candidate());
				candidate = &row.candidates.back();
				candidate->name = driver->name.String();
				candidate->isDefault = false;
				candidate->label = kind_label(driver->kind.IsEmpty()
					? "linuxkpi" : driver->kind.String(),
					driver->version.String());
			} else
				candidate = &*found;
			candidate->note = driver->note.IsEmpty()
				? driver->description.String() : driver->note.String();
			candidate->testStatus = driver->testStatus.String();
		}

		row.managed = binding != NULL || entry != NULL;
		if (binding != NULL) {
			row.driver = binding->driver;
			row.kindLabel = kind_label(binding->kind,
				binding->driver_version);
			row.why = reason_text(binding->reason, entry);
			row.light = binding->reason == DRIVER_POLICY_REASON_CHOSEN_MISSING
				? LIGHT_YELLOW : LIGHT_GREEN;
		} else if (entry != NULL && entry->state == "disabled") {
			row.why = std::string(B_TRANSLATE("Disabled"))
				+ (entry->reason.empty() ? "" : ": " + entry->reason);
			row.light = LIGHT_GREY;
			// crash strikes (design 5): "<driver> crashed twice[; was ...]"
			size_t crashedAt = entry->reason.find(" crashed twice");
			if (crashedAt != std::string::npos && crashedAt > 0) {
				row.crashed = entry->reason.substr(0, crashedAt);
				if (std::find_if(row.candidates.begin(), row.candidates.end(),
						[&](const Candidate& candidate) {
							return candidate.name == row.crashed;
						}) == row.candidates.end()) {
					Candidate candidate;
					candidate.name = row.crashed;
					candidate.isDefault = false;
					row.candidates.push_back(candidate);
				}
			}
		} else if (entry != NULL) {
			row.why = B_TRANSLATE("No driver: the chosen driver did not "
				"start");
			row.light = LIGHT_RED;
		} else if (!row.candidates.empty()) {
			row.why = B_TRANSLATE("No driver");
			row.light = LIGHT_RED;
		} else {
			row.why = B_TRANSLATE("Not managed");
			row.light = LIGHT_GREY;
		}
		if (pendingSwitch && row.light == LIGHT_GREEN && entry != NULL
			&& binding != NULL && entry->state == "chosen"
			&& entry->driver != binding->driver) {
			row.why = B_TRANSLATE("Switches at the next restart");
			row.light = LIGHT_YELLOW;
		}
		rows.push_back(row);
	}
}


// #pragma mark - status light column


class LightField : public BField {
public:
	LightField(Light light) : fLight(light) {}
	Light Value() const { return fLight; }
private:
	Light	fLight;
};


class LightColumn : public BTitledColumn {
public:
	LightColumn(float width)
		:
		BTitledColumn("", width, width, width, B_ALIGN_CENTER)
	{
	}

	virtual void DrawField(BField* field, BRect rect, BView* parent)
	{
		static const rgb_color kColors[] = {
			{ 60, 180, 75, 255 },	// green
			{ 230, 180, 20, 255 },	// yellow
			{ 160, 160, 160, 255 },	// grey
			{ 220, 50, 40, 255 }	// red
		};
		Light light = static_cast<LightField*>(field)->Value();
		float size = std::min(rect.Height(), rect.Width()) * 0.45f;
		BPoint center((rect.left + rect.right) / 2,
			(rect.top + rect.bottom) / 2);
		rgb_color old = parent->HighColor();
		parent->SetHighColor(kColors[light]);
		parent->FillEllipse(center, size / 2, size / 2);
		parent->SetHighColor(old);
	}

	virtual int CompareFields(BField* a, BField* b)
	{
		return static_cast<LightField*>(a)->Value()
			- static_cast<LightField*>(b)->Value();
	}

	virtual bool AcceptsField(const BField* field) const
	{
		return dynamic_cast<const LightField*>(field) != NULL;
	}
};


class LocationField : public BStringField {
public:
	LocationField(const char* text, const char* location)
		:
		BStringField(text),
		fLocation(location)
	{
	}
	const char* Location() const { return fLocation.c_str(); }
private:
	std::string	fLocation;
};


// #pragma mark - the switch, shared by the sheet and the test hook


/*!	Runs a change for the device at \a location: "use" \a driver, "disable"
	or "reset". Blocks for up to the verification time.
*/
static status_t
run_action(const char* location, const char* action, const char* driver,
	bool atBoot, std::string& message)
{
	DriverChoice::SwitchResult result;
	status_t status;
	if (strcmp(action, "use") == 0)
		status = DriverChoice::UseDriver(location, driver, atBoot, 20, result);
	else if (strcmp(action, "disable") == 0)
		status = DriverChoice::DisableDevice(location, result);
	else if (strcmp(action, "reset") == 0)
		status = DriverChoice::ResetDevice(location, result);
	else {
		message = "unknown action";
		return B_BAD_VALUE;
	}
	message = result.message;
	return status;
}


// #pragma mark - "Change driver..." sheet


class ChangeDriverWindow : public BWindow {
public:
	ChangeDriverWindow(BWindow* parent, BMessenger page, const DeviceRow& row)
		:
		BWindow(BRect(0, 0, 100, 100), B_TRANSLATE("Change driver"),
			B_FLOATING_WINDOW_LOOK, B_MODAL_SUBSET_WINDOW_FEEL,
			B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_AUTO_UPDATE_SIZE_LIMITS
				| B_CLOSE_ON_ESCAPE),
		fPage(page),
		fRow(row),
		fThread(-1)
	{
		AddToSubset(parent);

		BString title;
		title.SetToFormat(B_TRANSLATE("Driver for %s (%s)"),
			row.name.c_str(), row.location.c_str());
		BTextView* heading = wrapped_text("sheetTitle", title, be_bold_font);

		// the whole reason, which the page's Why column may cut short
		BString now;
		if (row.driver.empty())
			now = B_TRANSLATE("Now: no driver.");
		else {
			now.SetToFormat(B_TRANSLATE("Now: %s (%s)."),
				display_name(row.driver).c_str(), row.kindLabel.c_str());
		}
		if (!row.why.empty())
			now << " " << row.why.c_str();
		BTextView* reason = wrapped_text("sheetReason", now);

		fStatus = new BStringView("sheetStatus", "");
		BGroupView* choices = new BGroupView(B_VERTICAL, 0);
		BGroupLayout* layout = choices->GroupLayout();
		for (size_t i = 0; i < row.candidates.size(); i++) {
			const Candidate& candidate = row.candidates[i];
			BString label;
			label << display_name(candidate.name).c_str();
			if (!candidate.label.empty())
				label << " (" << candidate.label.c_str() << ")";
			if (candidate.isDefault)
				label << " " << B_TRANSLATE("(recommended)");
			BRadioButton* radio = new BRadioButton(candidate.name.c_str(),
				label, new BMessage(kMsgSheetPick));
			if (candidate.name == row.driver || candidate.name == row.crashed)
				radio->SetValue(B_CONTROL_ON);
			fRadios.push_back(radio);
			layout->AddView(radio);
			BString detail;
			if (!candidate.note.empty())
				detail << candidate.note.c_str();
			if (!candidate.testStatus.empty()) {
				if (!detail.IsEmpty())
					detail << " · ";
				detail << candidate.testStatus.c_str();
			}
			if (!detail.IsEmpty()) {
				BStringView* note = new BStringView("note", detail);
				BFont font;
				note->GetFont(&font);
				font.SetSize(font.Size() * 0.85f);
				note->SetFont(&font);
				note->SetHighUIColor(B_PANEL_TEXT_COLOR, B_DARKEN_1_TINT);
				BGroupView* indent = new BGroupView(B_HORIZONTAL, 0);
				indent->GroupLayout()->SetInsets(
					be_control_look->DefaultLabelSpacing() * 6, 0, 0, 0);
				indent->AddChild(note);
				layout->AddView(indent);
			}
		}
		if (row.candidates.empty()) {
			layout->AddView(new BStringView("none", B_TRANSLATE(
				"No driver on this system declares this device.")));
		}

		fUse = new BButton("useDriver", B_TRANSLATE("Use this driver"),
			new BMessage(kMsgSheetUse));
		fDisable = new BButton("disableDevice",
			B_TRANSLATE("Disable this device"), new BMessage(kMsgSheetDisable));
		fReset = new BButton("resetDevice", B_TRANSLATE("Reset to default"),
			new BMessage(kMsgSheetReset));
		fUse->SetEnabled(!row.candidates.empty());
		_UpdateUseLabel();

		// wrapped paragraphs, about 45 characters wide at any font size
		BTextView* hint = wrapped_text("sheetHint", B_TRANSLATE("The switch "
			"happens now when the current driver can stop; otherwise you are "
			"asked to switch at the next restart. A driver that does not "
			"start is replaced by the previous one."));
		float width = be_plain_font->StringWidth("m") * 45;
		BTextView* paragraphs[] = { heading, reason, hint };
		for (BTextView* paragraph : paragraphs) {
			paragraph->SetExplicitMinSize(BSize(width, B_SIZE_UNSET));
			paragraph->SetExplicitMaxSize(BSize(width, B_SIZE_UNSET));
		}
		fStatus->SetExplicitMaxSize(BSize(width, B_SIZE_UNSET));

		BLayoutBuilder::Group<>(this, B_VERTICAL)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(heading)
			.Add(reason)
			.Add(hint)
			.Add(choices)
			.Add(fStatus)
			.AddGroup(B_HORIZONTAL)
				.Add(fReset)
				.Add(fDisable)
				.AddGlue()
				.Add(fUse)
			.End();
		// the wrapped hint's height is known once the width is: size the
		// sheet to its layout before placing it
		GetLayout()->InvalidateLayout(true);
		ResizeToPreferred();
		CenterIn(parent->Frame());
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgSheetPick:
				_UpdateUseLabel();
				break;
			case kMsgSheetUse:
			{
				std::string chosen;
				for (BRadioButton* radio : fRadios) {
					if (radio->Value() == B_CONTROL_ON)
						chosen = radio->Name();
				}
				if (chosen.empty())
					break;
				if (chosen == fRow.driver) {
					fStatus->SetText(B_TRANSLATE("This driver runs the "
						"device already."));
					break;
				}
				BString text;
				text.SetToFormat(B_TRANSLATE("Starting %s" B_UTF8_ELLIPSIS),
					display_name(chosen).c_str());
				_Start("use", chosen, false, text);
				break;
			}
			case kMsgSheetDisable:
				_Start("disable", "", false,
					B_TRANSLATE("Stopping the driver" B_UTF8_ELLIPSIS));
				break;
			case kMsgSheetReset:
				_Start("reset", "", false, B_TRANSLATE("Resetting"
					B_UTF8_ELLIPSIS));
				break;
			case kMsgSheetDone:
				_Done(message);
				break;
			default:
				BWindow::MessageReceived(message);
		}
	}

private:
	struct Job {
		BMessenger		target;
		std::string		location;
		std::string		action;
		std::string		driver;
		bool			atBoot;
	};

	//! "Try again" while the driver switched off for crashing is picked
	void _UpdateUseLabel()
	{
		bool again = false;
		for (BRadioButton* radio : fRadios) {
			if (radio->Value() == B_CONTROL_ON && !fRow.crashed.empty()
				&& fRow.crashed == radio->Name()) {
				again = true;
			}
		}
		fUse->SetLabel(again ? B_TRANSLATE("Try again")
			: B_TRANSLATE("Use this driver"));
	}

	void _Start(const char* action, const std::string& driver, bool atBoot,
		const char* text)
	{
		if (fThread >= 0)
			return;
		fStatus->SetText(text);
		fUse->SetEnabled(false);
		fDisable->SetEnabled(false);
		fReset->SetEnabled(false);
		Job* job = new Job;
		job->target = BMessenger(this);
		job->location = fRow.location;
		job->action = action;
		job->driver = driver;
		job->atBoot = atBoot;
		fThread = spawn_thread(&_Run, "driver switch", B_NORMAL_PRIORITY, job);
		if (fThread < 0 || resume_thread(fThread) != B_OK) {
			delete job;
			fThread = -1;
		}
	}

	static status_t _Run(void* data)
	{
		Job* job = (Job*)data;
		std::string message;
		status_t status = run_action(job->location.c_str(),
			job->action.c_str(), job->driver.c_str(), job->atBoot, message);
		BMessage done(kMsgSheetDone);
		done.AddInt32("status", status);
		done.AddString("message", message.c_str());
		done.AddString("action", job->action.c_str());
		done.AddString("driver", job->driver.c_str());
		done.AddBool("atBoot", job->atBoot);
		job->target.SendMessage(&done);
		delete job;
		return B_OK;
	}

	void _Done(BMessage* message)
	{
		fThread = -1;
		status_t status = message->GetInt32("status", B_ERROR);
		BString action = message->GetString("action", "");
		BString driver = message->GetString("driver", "");
		BString text = message->GetString("message", "");

		if (status == B_BUSY && action == "use") {
			// in use: offer the next restart
			BString question;
			question.SetToFormat(B_TRANSLATE("The device is in use, so %s "
				"cannot start now. Switch at the next restart?"),
				display_name(driver.String()).c_str());
			BAlert* alert = new BAlert(B_TRANSLATE("Change driver"),
				question, B_TRANSLATE("Cancel"),
				B_TRANSLATE("At next restart"));
			alert->SetShortcut(0, B_ESCAPE);
			if (alert->Go() == 1) {
				_Start("use", driver.String(), true,
					B_TRANSLATE("Saving" B_UTF8_ELLIPSIS));
				return;
			}
		}

		BString shown;
		if (status == B_OK && action == "use") {
			shown.SetToFormat(message->GetBool("atBoot", false)
					? B_TRANSLATE("%s takes over at the next restart.")
					: B_TRANSLATE("Now using %s."),
				display_name(driver.String()).c_str());
		} else if (status == B_OK)
			shown = text;
		else {
			shown.SetToFormat(B_TRANSLATE("Not changed: %s"), text.String());
		}
		fStatus->SetText(shown);
		fUse->SetEnabled(!fRow.candidates.empty());
		fDisable->SetEnabled(true);
		fReset->SetEnabled(true);
		fPage.SendMessage(kMsgRefresh);
	}

	BMessenger					fPage;
	DeviceRow					fRow;
	std::vector<BRadioButton*>	fRadios;
	BStringView*				fStatus;
	BButton*					fUse;
	BButton*					fDisable;
	BButton*					fReset;
	thread_id					fThread;
};


// #pragma mark - the page


class DriversPage;
static DriversPage* sPage = NULL;
	// the page, for the test hooks ("deviceList" is a name other pages use
	// too, so the window cannot find it by name)


class DriversPage : public BGroupView {
public:
	DriversPage(BView* heading, bool printColumns)
		:
		BGroupView("devices", B_VERTICAL)
	{
		fList = new BColumnListView("deviceList", 0, B_FANCY_BORDER, true);
		float light = be_plain_font->Size() * 1.6f;
		// widths grow with the font (100 % = 12 pt); the details line
		// below the list shows what a column cuts short
		float scale = std::max(1.0f, be_plain_font->Size() / 12.0f);
		fList->AddColumn(new LightColumn(light), 0);
		fList->AddColumn(new BStringColumn(B_TRANSLATE("Device"),
			280 * scale, 60 * scale, 700 * scale, B_TRUNCATE_END), 1);
		fList->AddColumn(new BStringColumn(B_TRANSLATE("Location"),
			100 * scale, 40 * scale, 160 * scale, B_TRUNCATE_END), 2);
		fList->AddColumn(new BStringColumn(B_TRANSLATE("Driver"),
			170 * scale, 60 * scale, 360 * scale, B_TRUNCATE_END), 3);
		fList->AddColumn(new BStringColumn(B_TRANSLATE("Why"),
			240 * scale, 60 * scale, 700 * scale, B_TRUNCATE_END), 4);
		if (printColumns) {
			// "--fit": the titled columns against their titles, numbered
			// from 0 without the status light (batch 21, Control Panel
			// audit piece 4b; control_panel.devices_columns reads these)
			int32 index = 0;
			for (int32 i = 0; i < fList->CountColumns(); i++) {
				BString title;
				fList->ColumnAt(i)->GetColumnName(&title);
				if (title.IsEmpty())
					continue;
				printf("ControlPanel: column %" B_PRId32 " %.0f %.0f\n",
					index++, fList->ColumnAt(i)->Width(),
					ceilf(be_plain_font->StringWidth(title.String())));
			}
		}
		fList->SetExplicitMinSize(BSize(400 * scale, 220));
			// wider with the font, not taller: the page must still fit a
			// 768-pixel screen at 200 % (the list scrolls)
		fList->SetSelectionMessage(new BMessage(kMsgSelection));
		fList->SetInvocationMessage(new BMessage(kMsgChange));

		fDetails = wrapped_text("driverDetails", "");
		// as high as its text (a read-only text view's height follows
		// its width); weight 0 below gives the list the rest

		fSummary = new BStringView("devicesSummary", "");
		fShowAll = new BCheckBox("showAllDevices",
			B_TRANSLATE("Show all devices"), new BMessage(kMsgShowAll));
		fChange = new BButton("changeDriver",
			B_TRANSLATE("Change driver" B_UTF8_ELLIPSIS),
			new BMessage(kMsgChange));
		fChange->SetEnabled(false);
		fHistoryCheck = new BCheckBox("showHistory",
			B_TRANSLATE("Show the history of changes"),
			new BMessage(kMsgHistory));
		fHistory = new BTextView("driverHistory");
		fHistory->MakeEditable(false);
		fHistory->SetWordWrap(false);
		fHistoryScroll = new BScrollView("historyScroll", fHistory, 0, true,
			true);
		fHistoryScroll->SetExplicitMinSize(BSize(B_SIZE_UNSET,
			be_plain_font->Size() * 8));
		fHistoryScroll->Hide();

		BMessage* open = new BMessage('opnp');
			// kMsgOpenPreference in ControlPanel.cpp
		open->AddString("id", "devices");
		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(heading)
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fList, 1.0f)
			.Add(fDetails, 0.0f)
			.AddGroup(B_HORIZONTAL)
				.Add(fSummary)
				.AddGlue()
				.Add(fShowAll)
			.End()
			.AddGroup(B_HORIZONTAL)
				.Add(fChange)
				.Add(new BButton("linuxkpiManager", B_TRANSLATE(
					"Linux drivers" B_UTF8_ELLIPSIS), open))
				.AddGlue()
				.Add(new BButton("resetAllDrivers",
					B_TRANSLATE("Reset all drivers" B_UTF8_ELLIPSIS),
					new BMessage(kMsgResetAll)))
			.End()
			.Add(fHistoryCheck)
			.Add(fHistoryScroll);
		_Fill();
		sPage = this;
	}

	virtual ~DriversPage()
	{
		if (sPage == this)
			sPage = NULL;
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fList->SetTarget(this);
		fShowAll->SetTarget(this);
		fChange->SetTarget(this);
		fHistoryCheck->SetTarget(this);
		BButton* resetAll = dynamic_cast<BButton*>(
			FindView("resetAllDrivers"));
		if (resetAll != NULL)
			resetAll->SetTarget(this);

		// a change made elsewhere (the drivers command, lkpictl, a crash
		// strike, the settle job) shows at once: the library writes the
		// policy through rename(), an event in its directory
		BPath directory(DriverChoice::PolicyPath().c_str());
		node_ref ref;
		if (directory.GetParent(&directory) == B_OK
			&& BEntry(directory.Path()).GetNodeRef(&ref) == B_OK) {
			watch_node(&ref, B_WATCH_DIRECTORY, this);
		}
	}

	virtual void DetachedFromWindow()
	{
		stop_watching(this);
		BGroupView::DetachedFromWindow();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgSelection:
				fChange->SetEnabled(_Selected() != NULL);
				_UpdateDetails();
				break;
			case kMsgShowAll:
			case kMsgRefresh:
				_Fill();
				break;
			case B_NODE_MONITOR:
				_Fill();
				break;
			case kMsgChange:
			{
				const DeviceRow* row = _Selected();
				if (row != NULL && Window() != NULL) {
					(new ChangeDriverWindow(Window(), BMessenger(this),
						*row))->Show();
				}
				break;
			}
			case kMsgHistory:
				_SyncHistory();
				break;
			case kMsgResetAll:
				_ResetAll();
				break;
			default:
				BGroupView::MessageReceived(message);
		}
	}

	void HandleTest(BMessage* message)
	{
		BMessage reply(B_REPLY);
		if (message->what == kMsgDriverRows) {
			for (const DeviceRow& row : fRows) {
				if (!_Shown(row))
					continue;
				BString line;
				line.SetToFormat("%s\t%s\t%s\t%s\t%s", row.location.c_str(),
					row.name.c_str(), row.driver.c_str(), row.why.c_str(),
					light_name(row.light));
				reply.AddString("row", line);
				reply.AddString("class", row.className.c_str());
			}
			// the details line as shown (the selection's, or the hint)
			reply.AddString("details", fDetails->Text());
			// the history box as shown: hidden or not, and its text
			reply.AddBool("history_shown",
				!fHistoryScroll->IsHidden(fHistoryScroll));
			reply.AddString("history", fHistory->Text());
		} else if (message->what == kMsgDriverAction
			&& strcmp(message->GetString("action", ""), "select") == 0) {
			// selects the device's row (the details line, screenshots)
			status_t status = B_ENTRY_NOT_FOUND;
			const char* location = message->GetString("location", "");
			for (int32 i = 0; i < fList->CountRows(); i++) {
				BRow* item = fList->RowAt(i);
				LocationField* field
					= static_cast<LocationField*>(item->GetField(2));
				if (strcmp(field->Location(), location) == 0) {
					fList->DeselectAll();
					fList->AddToSelection(item);
					fList->ScrollTo(item);
					fChange->SetEnabled(true);
					_UpdateDetails();
					status = B_OK;
					break;
				}
			}
			reply.AddInt32("status", status);
		} else if (message->what == kMsgDriverAction
			&& strcmp(message->GetString("action", ""), "sheet") == 0) {
			// opens "Change driver..." for the device (screenshots)
			status_t status = B_ENTRY_NOT_FOUND;
			for (const DeviceRow& row : fRows) {
				if (row.location == message->GetString("location", "")
					&& Window() != NULL) {
					(new ChangeDriverWindow(Window(), BMessenger(this), row))
						->Show();
					status = B_OK;
				}
			}
			reply.AddInt32("status", status);
		} else if (message->what == kMsgDriverAction) {
			std::string text;
			status_t status = run_action(message->GetString("location", ""),
				message->GetString("action", ""),
				message->GetString("driver", ""), false, text);
			reply.AddInt32("status", status);
			reply.AddString("message", text.c_str());
			_Fill();
		}
		message->SendReply(&reply);
	}

private:
	//! Devices with a candidate, a choice or a problem; all with the box.
	bool _Shown(const DeviceRow& row) const
	{
		return fShowAll->Value() == B_CONTROL_ON || row.managed
			|| !row.candidates.empty() || row.light == LIGHT_RED
			|| row.light == LIGHT_YELLOW;
	}

	const DeviceRow* _Selected() const
	{
		BRow* selected = fList->CurrentSelection();
		if (selected == NULL)
			return NULL;
		LocationField* field = static_cast<LocationField*>(
			selected->GetField(2));
		for (const DeviceRow& row : fRows) {
			if (row.location == field->Location())
				return &row;
		}
		return NULL;
	}

	void _Fill()
	{
		collect_rows(fRows);
		fList->Clear();
		int32 shown = 0, chosen = 0, problems = 0;
		for (const DeviceRow& row : fRows) {
			if (!_Shown(row))
				continue;
			shown++;
			if (row.why == B_TRANSLATE("Chosen by you"))
				chosen++;
			if (row.light == LIGHT_RED || row.light == LIGHT_YELLOW)
				problems++;
			BString driver;
			if (!row.driver.empty()) {
				driver << display_name(row.driver).c_str() << " ("
					<< row.kindLabel.c_str() << ")";
			} else
				driver = "-";
			BRow* item = new BRow();
			item->SetField(new LightField(row.light), 0);
			item->SetField(new BStringField(row.name.c_str()), 1);
			item->SetField(new LocationField(row.location.c_str(),
				row.location.c_str()), 2);
			item->SetField(new BStringField(driver), 3);
			item->SetField(new BStringField(row.why.c_str()), 4);
			fList->AddRow(item);
			printf("ControlPanel: device %s %s (%s): %s, %s, %s\n",
				row.location.c_str(), row.name.c_str(), row.className.c_str(),
				driver.String(), row.why.c_str(), light_name(row.light));
		}
		BString summary;
		summary.SetToFormat(B_TRANSLATE("%" B_PRId32 " of %" B_PRIuSIZE
			" devices shown, %" B_PRId32 " chosen by you, %" B_PRId32
			" need attention"), shown, fRows.size(), chosen, problems);
		fSummary->SetText(summary);
		fChange->SetEnabled(false);
		_UpdateDetails();
		_SyncHistory();
	}

	/*!	The details line under the list: the selected device's full name,
		class, id, driver and reason, which the columns may cut short.
	*/
	void _UpdateDetails()
	{
		const DeviceRow* row = _Selected();
		if (row == NULL) {
			fDetails->SetText(B_TRANSLATE("Select a device to see its "
				"details."));
			return;
		}
		BString driver;
		if (row->driver.empty())
			driver = B_TRANSLATE("no driver");
		else {
			driver << display_name(row->driver).c_str() << " ("
				<< row->kindLabel.c_str() << ")";
		}
		// the class only when the name does not start with it
		BString name(row->name.c_str());
		if (name.FindFirst(row->className.c_str()) != 0)
			name << " (" << row->className.c_str() << ")";
		BString text;
		text.SetToFormat(B_TRANSLATE("%s, PCI %04x:%04x at %s. Driver: %s. "
			"%s"), name.String(), row->vendor, row->device,
			row->location.c_str(), driver.String(), row->why.c_str());
		fDetails->SetText(text);
	}

	/*!	Shows and fills the history box when its checkbox is on, hides it
		otherwise. Called on the checkbox's message and on every refill, so
		the box follows the checkbox even when its value was set without a
		message (scripting, a restored state).
	*/
	void _SyncHistory()
	{
		bool show = fHistoryCheck->Value() == B_CONTROL_ON;
		if (show)
			_FillHistory();
		if (show == fHistoryScroll->IsHidden(fHistoryScroll)) {
			if (show)
				fHistoryScroll->Show();
			else
				fHistoryScroll->Hide();
		}
	}

	void _FillHistory()
	{
		std::string text;
		FILE* file = fopen(DriverChoice::HistoryPath(), "r");
		if (file != NULL) {
			std::vector<std::string> lines;
			char line[1024];
			while (fgets(line, sizeof(line), file) != NULL)
				lines.push_back(line);
			fclose(file);
			size_t first = lines.size() > 200 ? lines.size() - 200 : 0;
			for (size_t i = lines.size(); i > first; i--)
				text += lines[i - 1];
		}
		fHistory->SetText(text.empty()
			? B_TRANSLATE("No changes yet.") : text.c_str());
	}

	void _ResetAll()
	{
		BAlert* alert = new BAlert(B_TRANSLATE("Reset all drivers"),
			B_TRANSLATE("Every device goes back to its default driver at the "
				"next restart, and copies of drivers to the system's. The "
				"history is kept."), B_TRANSLATE("Cancel"),
			B_TRANSLATE("Reset all"), NULL, B_WIDTH_AS_USUAL,
			B_WARNING_ALERT);
		alert->SetShortcut(0, B_ESCAPE);
		if (alert->Go() != 1)
			return;
		DriverChoice::Policy policy;
		policy.Load();
		std::vector<std::string> locations;
		for (const DriverChoice::DeviceEntry& entry : policy.Devices())
			locations.push_back(entry.device.location);
		for (const std::string& location : locations) {
			DriverChoice::SwitchResult result;
			DriverChoice::ResetDevice(location.c_str(), result);
		}
		for (const DriverChoice::DriverEntry& entry : policy.Drivers()) {
			DriverChoice::SwitchResult result;
			DriverChoice::SetCopy(entry.name.c_str(), "system", result);
		}
		_Fill();
	}

	BColumnListView*		fList;
	BTextView*				fDetails;
	BStringView*			fSummary;
	BCheckBox*				fShowAll;
	BButton*				fChange;
	BCheckBox*				fHistoryCheck;
	BTextView*				fHistory;
	BScrollView*			fHistoryScroll;
	std::vector<DeviceRow>	fRows;
};


}	// namespace


BView*
create_drivers_page(BView* heading, bool printColumns)
{
	return new DriversPage(heading, printColumns);
}


void
drivers_page_handle_test(BMessage* message)
{
	DriversPage* drivers = sPage;
	if (drivers == NULL) {
		BMessage reply(B_REPLY);
		reply.AddInt32("status", B_BAD_VALUE);
		message->SendReply(&reply);
		return;
	}
	drivers->HandleTest(message);
}

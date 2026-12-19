/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef DISPLAYS_VIEW_H
#define DISPLAYS_VIEW_H


#include <Accelerant.h>
#include <Messenger.h>
#include <Screen.h>
#include <String.h>
#include <View.h>
#include <Window.h>

#include <vector>


class BButton;
class BCheckBox;
class BMenuField;
class BPopUpMenu;
class BSlider;
class BSpinner;
class BStringView;
class ArrangementView;


/*!	Screen -> Displays: one page for every display setting (Renga, batch 4;
	built as a page for the Control Panel, F-28, so it has no window of its
	own: DisplaysWindow hosts it for now).

	Arrangement, per-display resolution and refresh rate, scale, rotation,
	primary display and mirroring, VRR and HDR, colour profile, the Wayland
	switch, workspaces and GPU information. What the system or the driver
	cannot do yet is shown greyed with a note that says why, so the page
	does not change shape when support arrives (the multi-head interface,
	<add-ons/graphics/MultiHead.h>, and the GPU stage).
*/
class DisplaysView : public BView {
public:
								DisplaysView();
			/*!	The Control Panel's page (audit piece 9): workspaces and
				the Wayland and X11 switches are on other pages there, so
				this shows buttons that send \a showPage (with "id"
				"workspaces" or "renguin") to the window instead; the old
				dual-head settings open Screen ("--legacy").
			*/
								DisplaysView(uint32 showPage);

	virtual	void				AttachedToWindow();
	virtual	void				MessageReceived(BMessage* message);

			// for the harness
			int32				CountDisplays() const;
			int32				CountModes() const;
			bool				ModeAt(int32 index, display_mode* mode) const;
			bool				FeatureEnabled(const char* name) const;
			const char*			GpuName() const;
			// Renga (batch 6, several outputs)
			bool				IsPrimary(int32 index) const;
			int32				MirrorOf(int32 index) const;
			BRect				DisplayFrame(int32 index) const;
			void				SelectDisplay(int32 index)
									{ _SelectDisplay(index); }
			status_t			ApplyArrangement(int32 primary,
									int32 mirrorOf, int32 position);
									// position: kPosition* of the selected
									// display relative to the primary
			static status_t		WriteDisplaySettings(const char* text);

			// Renga (batch 21, audit piece 1): a new mode is kept only when
			// "Keep" is pressed in the countdown that follows; otherwise
			// the old one comes back (Screen's AlertWindow)
			status_t			ApplyMode(int32 index);
			bool				RevertPending() const;

private:
			void				_ScanDisplays();
			void				_SelectDisplay(int32 index);
			void				_FillModes();
			void				_FillRefreshRates();
			void				_UpdateModeChoice();
			void				_UpdateGpuInfo();
			void				_Apply();
			void				_AskToKeep();
			void				_Revert();
			void				_Keep();
			status_t			_WriteSettings();
			void				_UpdateControls();
			BView*				_Feature(const char* name, BView* control,
									const char* note);
			void				_Init();
			void				_UpdateBrightness();
			void				_FillVideoDecoding();
			status_t			_WriteVideoDecoding(const char* choice);

			struct Display {
				screen_id		id;
				BRect			frame;
				BString			name;
				uint32			output;		// the accelerant's number
				bool			primary;
				bool			enabled;
				int32			mirrorOf;	// index in fDisplays, or -1
				uint32			width;
				uint32			height;
			};

			std::vector<Display> fDisplays;
			int32				fCurrent;
			std::vector<display_mode> fModes;

			ArrangementView*	fArrangement;
			BPopUpMenu*			fDisplayMenu;
			BMenuField*			fDisplayField;
			BPopUpMenu*			fResolutionMenu;
			BMenuField*			fResolutionField;
			BPopUpMenu*			fRefreshMenu;
			BMenuField*			fRefreshField;
			BView*				fModesNote;
			BMenuField*			fScaleField;
			BMenuField*			fRotationField;
			BCheckBox*			fPrimaryBox;
			BCheckBox*			fMirrorBox;
			BMenuField*			fPositionField;
			BPopUpMenu*			fPositionMenu;
			BCheckBox*			fEnabledBox;
			BCheckBox*			fVrrBox;
			BCheckBox*			fHdrBox;
			BMenuField*			fColorField;
			BCheckBox*			fWaylandBox;
			BCheckBox*			fXWaylandBox;
			BSpinner*			fWorkspaces;
			BStringView*		fGpuName;
			BStringView*		fGpuChipset;
			BStringView*		fGpuMemory;
			BStringView*		fGpuDriver;
			BButton*			fApplyButton;
			// audit piece 9
			uint32				fShowPage;		// 0: in Screen
			BSlider*			fBrightness;
			BPopUpMenu*			fVideoMenu;
			BMenuField*			fVideoField;
			BButton*			fDualHead;

			// what "Undo" or the end of the countdown puts back
			bool				fRevertToMode;
			screen_id			fRevertScreen;
			display_mode		fRevertMode;
			display_mode		fAppliedMode;
			bool				fRevertToSettings;
			std::vector<Display> fRevertDisplays;
			BMessenger			fRevertAlert;
};


class DisplaysWindow : public BWindow {
public:
								DisplaysWindow();
};


#endif	// DISPLAYS_VIEW_H

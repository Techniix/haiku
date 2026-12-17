/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef FLATPAK_VIEW_H
#define FLATPAK_VIEW_H


#include <GroupView.h>
#include <String.h>

#include <vector>


class BButton;
class BListView;
class BStringView;
class BTextControl;
class BTextView;
namespace BPrivate {
	class WrappingNote;
}


/*!	R5 PR B: the Renguin Manager's "Flatpak" tab. Whether Flatpak's
	programs run sandboxed (and so whether the permissions shown are
	enforced), a search of the remotes with Install, the installed
	applications with Remove and the selected one's permissions, and a
	button that adds the Flathub remote. Flatpak runs in a thread of its
	own (RenguinFlatpak, FlatpakModel.h); the tab shows what it is doing and
	keeps its buttons off meanwhile.
*/
class FlatpakView : public BGroupView {
public:
								FlatpakView();
	virtual						~FlatpakView();

	virtual	void				AttachedToWindow();
	virtual	void				MessageReceived(BMessage* message);

			void				Refresh();

private:
			void				_Start(uint32 operation, const char* first,
									const char* second = NULL);
			void				_Finished(BMessage* message);
			void				_SetBusy(bool busy);
			void				_ShowState();
			void				_InstalledSelected();
			void				_RunPending();

	static	status_t			_Worker(void* data);

			BPrivate::WrappingNote*	fState;
				// wraps (BPrivate::WrappingNote, batch 21)
			BTextControl*		fSearchText;
			BButton*			fSearchButton;
			BListView*			fResults;
			BButton*			fInstall;
			BListView*			fInstalled;
			BButton*			fRemove;
			BTextView*			fPermissions;
			BButton*			fAddFlathub;
			BStringView*		fStatus;

			std::vector<BString> fResultIDs;
			std::vector<BString> fResultRemotes;
			std::vector<BString> fInstalledIDs;
			bool				fBusy;
			bool				fListPending;
				// review of PR #116: Refresh() while busy
			BString				fPendingPermissions;
				// the selection's, asked for while busy
};


#endif	// FLATPAK_VIEW_H

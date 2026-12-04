/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef RENGA_BOUNDARY_CHOICES_H
#define RENGA_BOUNDARY_CHOICES_H


#include <Message.h>
#include <String.h>
#include <StringList.h>


/*!	Renga (M-4 PR 5, docs/design/renga-package-boundary.md, section 3):
	Renga Depot's questions before a package from another source replaces
	or shadows one of Renga's packages, and what they decided.

	- Ask() shows the question (Cancel is the default). The preflight
	  (MainWindow::_QuickPreflightForPkgInstall) asks before an install
	  whose package libpackage would hide; InstallPackageProcess asks when
	  the plan is refused (BPackageBoundaryException) and reruns it with
	  the override.
	- AllowForInstall() / TakeAllowed(): the Renga package names the
	  preflight's "Install anyway" covers, for the install of that package
	  only.
	- Harness images only (the 'Trdb' hook, renga_depot_test): with a
	  harness answer set, Ask() records the question and answers it
	  without a window, the result window is confirmed without being shown
	  (its lines recorded), and the restore point line is recorded.
*/
class RengaBoundaryChoices {
public:
	static	bool				Ask(const BString& title,
									const BString& text,
									const BString& yesLabel);

	// The names of the installed Renga packages (system and home) and of
	// the image's system packages: what the model loader's override names,
	// so that Depot lists the candidates libpackage would hide (with a
	// badge) instead of leaving them out.
	static	BStringList			RengaPackageNames();

	static	void				AllowForInstall(const BString& packageName,
									const BStringList& rengaNames);
	static	BStringList			TakeAllowed(const BString& packageName);

	// harness images only
	static	void				SetHarnessAnswer(const BString& answer);
									// "cancel", "replace"; "" for none
	static	bool				HasHarnessAnswer();
	static	void				RecordResultLines(const BStringList& lines);
	static	void				RecordPairs(const BStringList& pairs);
	static	void				RecordRestorePoint(const BString& text);
	static	void				RecordDone();
	static	void				HarnessReport(BMessage& reply);
};


#endif	// RENGA_BOUNDARY_CHOICES_H

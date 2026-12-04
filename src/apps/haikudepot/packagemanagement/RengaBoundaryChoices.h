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

	- Ask() shows the question (Cancel is the default). InstallPackageProcess
	  asks before an install whose package libpackage would hide (its
	  preflight, PR 6) and when the plan is refused
	  (BPackageBoundaryException), and reruns it with the override.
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

	// M-4 PR 6: the names the model loader found, for the Source column's
	// badge (refreshed with every model load)
	static	void				SetModelRengaNames(const BStringList& names);
	static	bool				IsModelRengaName(const BString& name);

	// harness images only
	static	void				SetHarnessAnswer(const BString& answer);
									// "cancel", "replace", "wait" (hold
									// the question until ResumeHarness());
									// "" for none
	static	void				ResumeHarness(const BString& answer);
	static	bool				HasHarnessAnswer();
	static	void				RecordResultLines(const BStringList& lines);
	static	void				RecordPairs(const BStringList& pairs);
	static	void				RecordRestorePoint(const BString& text);
	static	void				RecordDone();
	static	void				RecordError(const BString& text);
	static	void				HarnessReport(BMessage& reply);
};


#endif	// RENGA_BOUNDARY_CHOICES_H

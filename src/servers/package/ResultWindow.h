/*
 * Copyright 2013, Ingo Weinhold, ingo_weinhold@gmx.de.
 * Distributed under the terms of the MIT License.
 */
#ifndef RESULT_WINDOW_H
#define RESULT_WINDOW_H


#include <map>
#include <set>

#include <ObjectList.h>
#include <StringList.h>
#include <Window.h>


namespace BPackageKit {
	class BSolverPackage;
	namespace BManager {
		namespace BPrivate {
			class BPackageManager;
		}
	}
}

using BPackageKit::BSolverPackage;

class BButton;
class BGroupLayout;
class BGroupView;


class ResultWindow : public BWindow {
public:
			typedef std::set<BSolverPackage*> PackageSet;
			typedef BObjectList<BSolverPackage> PackageList;

public:
								ResultWindow();
	virtual						~ResultWindow();

			bool				AddLocationChanges(const char* location,
									const PackageList& packagesToInstall,
									const PackageSet& packagesAlreadyAdded,
									const PackageList& packagesToUninstall,
									const PackageSet& packagesAlreadyRemoved);
			bool				Go();

			// Renga (M-4 PR 5): with a manager set before the changes are
			// added, a package that replaces or shadows a Renga package
			// gets its origins and the mark "replaces a Renga package"
			// (BPackageManager::RengaCrossingFor()).
			void				SetRengaMarks(const BPackageKit::BManager
									::BPrivate::BPackageManager* manager)
									{ fRengaMarks = manager; }
			const BStringList&	Lines() const
									{ return fLines; }
									// every package line added

	virtual	bool				QuitRequested();
	virtual	void				MessageReceived(BMessage* message);

private:
			bool				_AddPackages(BGroupLayout* packagesGroup,
									const PackageList& packages,
									const PackageSet& ignorePackages,
									bool install);

private:
			sem_id				fDoneSemaphore;
			bool				fClientWaiting;
			bool				fAccepted;
			BGroupView*			fContainerView;
			BButton*			fCancelButton;
			BButton*			fApplyButton;
			const BPackageKit::BManager::BPrivate::BPackageManager*
								fRengaMarks;
			BStringList			fLines;
};


#endif	// RESULT_WINDOW_H

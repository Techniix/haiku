/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef HOLD_PACKAGE_PROCESS_H
#define HOLD_PACKAGE_PROCESS_H


#include "AbstractPackageProcess.h"


/*!	Renga: holds an installed package at its version, or releases it, as
	"pkgman hold" and "pkgman unhold" do (RenkuOS #485).
*/
class HoldPackageProcess : public AbstractPackageProcess {
public:
								HoldPackageProcess(const BString& packageName,
									Model* model, bool hold);
	virtual						~HoldPackageProcess();

	virtual	const char*			Name() const;
	virtual	const BString		Description();

protected:
	virtual	status_t			RunInternal();

private:
			bool				fHold;
};


#endif	// HOLD_PACKAGE_PROCESS_H

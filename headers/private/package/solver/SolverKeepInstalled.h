/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _PACKAGE__SOLVER__PRIVATE__SOLVER_KEEP_INSTALLED_H_
#define _PACKAGE__SOLVER__PRIVATE__SOLVER_KEEP_INSTALLED_H_


#include <SupportDefs.h>


class BStringList;


namespace BPackageKit {
namespace BPrivate {


/*!	A full sync that keeps named installed packages (RenkuOS #485, for held
	packages). RenkuOS appended this to the public BSolver as a pure
	virtual; Renga keeps BSolver's vtable as it is (add-only ABI) and offers
	it as this private interface instead, which the libsolv solver
	implements. BPackageManager finds it with dynamic_cast and falls back to
	a plain FullSync() for a solver without it.
*/
class SolverKeepInstalled {
public:
	virtual						~SolverKeepInstalled() {}

	virtual	status_t			FullSync(const BStringList& keepInstalled) = 0;
};


}	// namespace BPrivate
}	// namespace BPackageKit


#endif	// _PACKAGE__SOLVER__PRIVATE__SOLVER_KEEP_INSTALLED_H_

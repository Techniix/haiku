/*
 * Copyright 2013-2014, Haiku, Inc. All Rights Reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Ingo Weinhold <ingo_weinhold@gmx.de>
 */
#ifndef _PACKAGE__MANAGER__PRIVATE__EXCEPTIONS_H_
#define _PACKAGE__MANAGER__PRIVATE__EXCEPTIONS_H_


#include <StringList.h>

#include <package/CommitTransactionResult.h>
#include <package/Context.h>


namespace BPackageKit {

namespace BManager {

namespace BPrivate {


class BException {
public:
								BException();
								BException(const BString& message);

			const BString&		Message() const
									{ return fMessage; }

protected:
			BString				fMessage;
};


class BFatalErrorException : public BException {
public:
								BFatalErrorException();
								BFatalErrorException(const char* format, ...);
								BFatalErrorException(status_t error,
									const char* format, ...);
								BFatalErrorException(
									const BCommitTransactionResult& result);

			const BString&		Details() const
									{ return fDetails; }
			BFatalErrorException& SetDetails(const BString& details);

			status_t			Error() const
									{ return fError; }

			bool				HasCommitTransactionFailed() const
									{ return fCommitTransactionFailed; }
			const BCommitTransactionResult& CommitTransactionResult() const
									{ return fCommitTransactionResult; }

private:
			BString				fDetails;
			status_t			fError;
			BCommitTransactionResult fCommitTransactionResult;
			bool				fCommitTransactionFailed;
};


/*!	Renga (M-4, docs/design/renga-package-boundary.md, section 2): the plan
	would replace or shadow Renga packages with packages from other sources,
	and no override covers it. A BFatalErrorException, so that catch sites
	that do not know it print the message and stop. Message() lists each
	crossing with both packages, versions and sources. OverrideNames() are
	the names an override must cover (pkgman --allow-non-renga=<names>);
	ConfirmationPairs() the exact pairs, as the package daemon will check
	them.
*/
class BPackageBoundaryException : public BFatalErrorException {
public:
								BPackageBoundaryException(
									const BString& message,
									const BStringList& overrideNames,
									const BStringList& confirmationPairs);

			const BStringList&	OverrideNames() const
									{ return fOverrideNames; }
			const BStringList&	ConfirmationPairs() const
									{ return fConfirmationPairs; }

private:
			BStringList			fOverrideNames;
			BStringList			fConfirmationPairs;
};


class BAbortedByUserException : public BException {
public:
								BAbortedByUserException();
};


class BNothingToDoException : public BException {
public:
								BNothingToDoException();
};


}	// namespace BPrivate

}	// namespace BManager

}	// namespace BPackageKit


#endif	// _PACKAGE__MANAGER__PRIVATE__EXCEPTIONS_H_

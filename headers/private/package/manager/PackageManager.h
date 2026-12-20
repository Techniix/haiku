/*
 * Copyright 2013-2015, Haiku, Inc. All Rights Reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Ingo Weinhold <ingo_weinhold@gmx.de>
 *		Rene Gollent <rene@gollent.com>
 */
#ifndef _PACKAGE__MANAGER__PRIVATE__PACKAGE_MANAGER_H_
#define _PACKAGE__MANAGER__PRIVATE__PACKAGE_MANAGER_H_


#include <map>
#include <string>

#include <Directory.h>
#include <ObjectList.h>
#include <StringList.h>
#include <package/Context.h>
#include <package/PackageDefs.h>
#include <package/PackageRoster.h>
#include <package/RepositoryConfig.h>
#include <package/solver/Solver.h>
#include <package/solver/SolverRepository.h>

#include <package/ActivationTransaction.h>
#include <package/DaemonClient.h>
#include <package/Job.h>


namespace BPackageKit {


class BCommitTransactionResult;


namespace BManager {

namespace BPrivate {


using BPackageKit::BPrivate::BActivationTransaction;
using BPackageKit::BPrivate::BDaemonClient;


class BPackageManager : protected BSupportKit::BJobStateListener {
public:
			class RemoteRepository;
			class LocalRepository;
			class MiscLocalRepository;
			class InstalledRepository;
			class Transaction;
			class InstallationInterface;
			class ClientInstallationInterface;
			class UserInteractionHandler;
			// Renga package boundary (M-4)
			struct HiddenForeignCandidate;
			struct RengaCrossing;

			typedef BObjectList<RemoteRepository, true> RemoteRepositoryList;
			typedef BObjectList<InstalledRepository> InstalledRepositoryList;
			typedef BObjectList<BSolverPackage> PackageList;
			typedef BObjectList<Transaction, true> TransactionList;
			typedef BObjectList<HiddenForeignCandidate>
				HiddenForeignCandidateList;
			typedef BObjectList<RengaCrossing> RengaCrossingList;

			enum {
				B_ADD_INSTALLED_REPOSITORIES	= 0x01,
				B_ADD_REMOTE_REPOSITORIES		= 0x02,
				B_REFRESH_REPOSITORIES			= 0x04,
			};

public:
								BPackageManager(
									BPackageInstallationLocation location,
									InstallationInterface*
										installationInterface,
									UserInteractionHandler*
										userInteractionHandler);
	virtual						~BPackageManager();

			void				Init(uint32 flags);

			void				SetDebugLevel(int32 level);
									// 0 - 10 (passed to libsolv)

			BSolver*			Solver() const
									{ return fSolver; }

			const InstalledRepository* SystemRepository() const
									{ return fSystemRepository; }
			const InstalledRepository* HomeRepository() const
									{ return fHomeRepository; }
			const InstalledRepositoryList& InstalledRepositories() const
									{ return fInstalledRepositories; }
			const RemoteRepositoryList& OtherRepositories() const
									{ return fOtherRepositories; }

			void				Install(const char* const* packages,
									int packageCount, bool refresh = true);
			void				Install(const BSolverPackageSpecifierList&
									packages, bool refresh = true);
			void				Uninstall(const char* const* packages,
									int packageCount);
			void				Uninstall(const BSolverPackageSpecifierList&
									packages);
			void				Autoremove();

			// Renga: whether Uninstall() also removes the auto-installed
			// packages nothing needs anymore (RenkuOS #241). On by default;
			// off, Uninstall() removes only what was asked for and what
			// depends on it, as before, and Autoremove() is left to do it.
			// System setting "package-autoremove", read per transaction.
	static	bool				IsAutoremoveOnUninstallEnabled();
	static	status_t			SetAutoremoveOnUninstall(bool enabled);

			// Renga: the held packages of a location (RenkuOS #485), read
			// without Init(), for Renga Depot's package actions
	static	void				ReadHeldPackages(
									BPackageInstallationLocation location,
									BStringList& _packages);
			void				Update(const char* const* packages,
									int packageCount);
			void				Update(const BSolverPackageSpecifierList&
									packages);
			// Renga: without refreshing the repository caches (pkgman
			// update -R)
			void				Update(const char* const* packages,
									int packageCount, bool refresh);
			void				Update(const BSolverPackageSpecifierList&
									packages, bool refresh);
			void				FullSync();
			// Renga: without refreshing the repository caches (pkgman
			// full-sync -R)
			void				FullSync(bool refresh);

			void				VerifyInstallation();

			// Renga package boundary (M-4, docs/design/
			// renga-package-boundary.md, sections 2 to 4). Set before
			// Init(): the names of the packages whose crossings the user
			// allows: a name covers a crossing when it is the Renga
			// package's name (for a listed system package name, that
			// name), never the foreign package's. Never implied by
			// non-interactive mode.
			void				SetRengaBoundaryOverride(
									const BStringList& names);
			const BStringList&	RengaBoundaryOverride() const;
			bool				IsRengaBoundaryGuardEnabled() const;
									// the switch, read by Init()
			const HiddenForeignCandidateList& HiddenForeignCandidates() const;
									// every candidate hidden by Init()
			const RengaCrossingList& RengaCrossings() const;
									// the crossings of the last plan: all
									// of them allowed (override or switch
									// off), or the plan was refused
			const RengaCrossing* RengaCrossingFor(
									const BSolverPackage* package) const;
									// the first crossing whose foreign
									// side is package, or NULL
			BStringList			RengaConfirmations() const;
									// the exact pairs the override
									// confirmed ("<renga file> -> <foreign
									// file>", "system:<name> -> <file>"),
									// for the package daemon (PR 3)
			BString				RengaOrigin(const BSolverPackage* package)
									const;
									// RengaBoundary::Origin() with the
									// package's repository

			void				SetAutoInstalled(const char* const* packages,
									int packageCount, bool autoInstalled);
			void				SetHeld(const char* const* packages,
									int packageCount, bool held);
			void				GetHeldPackages(BStringList& _packages);


	virtual	status_t			DownloadPackage(const BString& fileURL,
									const BEntry& targetEntry,
									const BString& checksum);
	virtual	status_t			RefreshRepository(
									const BRepositoryConfig& repoConfig);

protected:
			InstalledRepository& InstallationRepository();

protected:
			// BJobStateListener
	virtual	void				JobStarted(BSupportKit::BJob* job);
	virtual	void				JobProgress(BSupportKit::BJob* job);
	virtual	void				JobSucceeded(BSupportKit::BJob* job);

private:
			void				_HandleProblems();
			void				_AnalyzeResult();
			void				_ConfirmChanges(bool fromMostSpecific = false);
			void				_ApplyPackageChanges(
									bool fromMostSpecific = false);
			void				_PreparePackageChanges(
									InstalledRepository&
										installationRepository);
			void				_CommitPackageChanges(Transaction& transaction);

			void				_ClonePackageFile(
									LocalRepository* repository,
									BSolverPackage* package,
							 		const BEntry& entry);
			int32				_FindBasePackage(const PackageList& packages,
									const BPackageInfo& info);

			void				_UninstallPackages(PackageList& packages,
									bool removeOrphans);
			void				_AddOrphanedPackages(PackageList& packages);
			void				_GetPackageNames(
									const BSolverPackageSpecifierList& packages,
									BStringList& _names);
			void				_UpdateAutoInstalledPackages(
									const BStringList& requestedPackages,
									const BStringList& installedPackages);
	static	void				_ReadPackageNames(
									BPackageInstallationLocation location,
									const char* fileName,
									BStringList& _packages);
			status_t			_WritePackageNames(
									BPackageInstallationLocation location,
									const char* fileName,
									const BStringList& packages);

			void				_AddInstalledRepository(
									InstalledRepository* repository);
			void				_AddRemoteRepository(BPackageRoster& roster,
									const char* name, bool refresh);
			status_t			_GetRepositoryCache(BPackageRoster& roster,
									const BRepositoryConfig& config,
									bool refresh, BRepositoryCache& _cache);

			void				_AddPackageSpecifiers(
									const char* const* searchStrings,
									int searchStringCount,
									BSolverPackageSpecifierList& specifierList);
			bool				_IsLocalPackage(const char* fileName);
			BSolverPackage*		_AddLocalPackage(const char* fileName);

			bool				_NextSpecificInstallationLocation();

			// Renga package boundary
			struct RengaBoundaryState;

			void				_InitRengaBoundary();
			void				_SnapshotInstalledRepository(
									InstalledRepository* repository);
			void				_HideForeignCandidates(
									RemoteRepository* repository);
			int32				_HidingRule(const BPackageInfo& info,
									int32 location,
									const BPackageInfo** _renga) const;
			bool				_IsRengaOverridden(const BString& rengaName)
									const;
			void				_CheckRengaBoundary(
									InstalledRepository& repository);
			void				_ReportHiddenForeignCandidates(
									bool withProblems);

protected:
			int32				fDebugLevel;
			BPackageInstallationLocation fLocation;
			BSolver*			fSolver;
			InstalledRepository* fSystemRepository;
			InstalledRepository* fHomeRepository;
			InstalledRepositoryList fInstalledRepositories;
			RemoteRepositoryList fOtherRepositories;
			MiscLocalRepository* fLocalRepository;
			TransactionList		fTransactions;
			BStringList			fHeldPackages;

			// must be set by the derived class
			InstallationInterface* fInstallationInterface;
			UserInteractionHandler* fUserInteractionHandler;

private:
			RengaBoundaryState*	fRengaBoundary;
};


/*!	A package of a remote repository that Init() kept out of the solver: it
	is not a Renga package, and installing it would replace or shadow the
	installed Renga package rengaName (or it has the name of a system
	package the image ships: rengaName is that name, rengaVersion empty).
	Reported to the UserInteractionHandler only when it matters: newer than
	that Renga package (update, full-sync), matching a requested specifier,
	or providing a dependency named in a solver problem.
*/
struct BPackageManager::HiddenForeignCandidate {
								HiddenForeignCandidate();
								~HiddenForeignCandidate();

			BString				ToString() const;
									// "kept <renga> (Renga); <repository>
									// (<origin>) offers <package>, not
									// taken"

			BSolverPackage*		package;
									// owned; no longer in its repository
			BString				repositoryName;
			BString				origin;
			BString				rengaName;
			BString				rengaVersion;
			BString				rengaOrigin;
			int32				rule;
									// RengaBoundary::RULE_*
			bool				reported;
};


//! One crossing of a plan (RengaBoundary::FindCrossings()), with sources.
struct BPackageManager::RengaCrossing {
								RengaCrossing();

			BString				ToString() const;
									// "<renga> (<origin>) -> <foreign> from
									// <source> (<origin>): <reason>"

			BString				rengaName;
									// for RULE_LISTED_SYSTEM_NAME the
									// listed name, rengaVersion empty
			BString				rengaVersion;
			BString				rengaOrigin;
			BString				foreignName;
			BString				foreignVersion;
			BString				foreignSource;
									// "repository <name>", "local file" or
									// "installed"
			BString				foreignOrigin;
			const BSolverPackage* foreignPackage;
			BPackageInstallationLocation location;
			int32				rule;
			bool				allowed;
									// override or switch off
			BString				confirmationPair;
};


class BPackageManager::RemoteRepository : public BSolverRepository {
public:
								RemoteRepository(
									const BRepositoryConfig& config);

			const BRepositoryConfig& Config() const;

private:
			BRepositoryConfig	fConfig;
};


class BPackageManager::LocalRepository : public BSolverRepository {
public:
								LocalRepository();
								LocalRepository(const BString& name);

	virtual	void				GetPackagePath(BSolverPackage* package,
									BPath& _path) = 0;
};


class BPackageManager::MiscLocalRepository : public LocalRepository {
public:
								MiscLocalRepository();

			BSolverPackage*		AddLocalPackage(const char* fileName);

	virtual	void				GetPackagePath(BSolverPackage* package,
									BPath& _path);

private:
			typedef std::map<BSolverPackage*, std::string> PackagePathMap;
private:
			PackagePathMap		fPackagePaths;
};


class BPackageManager::InstalledRepository : public LocalRepository {
public:
			typedef BObjectList<BSolverPackage> PackageList;

public:
								InstalledRepository(const char* name,
									BPackageInstallationLocation location,
									int32 priority);

			BPackageInstallationLocation Location() const
									{ return fLocation; }
			const char*			InitialName() const
									{ return fInitialName; }
			int32				InitialPriority() const
									{ return fInitialPriority; }

	virtual	void				GetPackagePath(BSolverPackage* package,
									BPath& _path);

			void				DisablePackage(BSolverPackage* package);
									// throws, if already disabled
			bool				EnablePackage(BSolverPackage* package);
									// returns whether it was disabled

			PackageList&		PackagesToActivate()
									{ return fPackagesToActivate; }
			PackageList&		PackagesToDeactivate()
									{ return fPackagesToDeactivate; }

			bool				HasChanges() const;
			void				ApplyChanges();

private:
			BObjectList<BSolverPackage, true> fDisabledPackages;
			PackageList			fPackagesToActivate;
			PackageList			fPackagesToDeactivate;
			const char*			fInitialName;
			BPackageInstallationLocation fLocation;
			int32				fInitialPriority;
};


class BPackageManager::Transaction {
public:
								Transaction(InstalledRepository& repository);
								~Transaction();

			InstalledRepository& Repository()
									{ return fRepository; }
			BActivationTransaction& ActivationTransaction()
									{ return fTransaction; }
			BDirectory&			TransactionDirectory()
									{ return fTransactionDirectory; }

private:
			InstalledRepository& fRepository;
			BActivationTransaction fTransaction;
			BDirectory			fTransactionDirectory;
};


class BPackageManager::InstallationInterface {
public:
	virtual						~InstallationInterface();

	virtual	void				InitInstalledRepository(
									InstalledRepository& repository) = 0;
	virtual	void				ResultComputed(InstalledRepository& repository);

	virtual	status_t			PrepareTransaction(Transaction& transaction)
									= 0;
	virtual	status_t			CommitTransaction(Transaction& transaction,
									BCommitTransactionResult& _result) = 0;
};


class BPackageManager::ClientInstallationInterface
	: public InstallationInterface {
public:
								ClientInstallationInterface();
	virtual						~ClientInstallationInterface();

	virtual	void				InitInstalledRepository(
									InstalledRepository& repository);

	virtual	status_t			PrepareTransaction(Transaction& transaction);
	virtual	status_t			CommitTransaction(Transaction& transaction,
									BCommitTransactionResult& _result);

private:
			BDaemonClient		fDaemonClient;
};


class BPackageManager::UserInteractionHandler {
public:
	virtual						~UserInteractionHandler();

	virtual	void				HandleProblems();
	virtual	void				ConfirmChanges(bool fromMostSpecific);

	virtual	void				Warn(status_t error, const char* format, ...);

	virtual	void				ProgressPackageDownloadStarted(
									const char* packageName);
	virtual	void				ProgressPackageDownloadActive(
									const char* packageName,
									float completionPercentage,
									off_t bytes, off_t totalBytes);
	virtual	void				ProgressPackageDownloadComplete(
									const char* packageName);
	virtual	void				ProgressPackageChecksumStarted(
									const char* title);
	virtual	void				ProgressPackageChecksumComplete(
									const char* title);

	virtual	void				ProgressStartApplyingChanges(
									InstalledRepository& repository);
	virtual	void				ProgressTransactionCommitted(
									InstalledRepository& repository,
									const BCommitTransactionResult& result);
	virtual	void				ProgressApplyingChangesDone(
									InstalledRepository& repository);

	// Renga (M-4): candidates hidden from the solver that matter for this
	// command; each is passed once. The default does nothing.
	virtual	void				ReportHiddenForeignCandidates(
									const HiddenForeignCandidateList&
										candidates);
};


}	// namespace BPrivate

}	// namespace BManager

}	// namespace BPackageKit


#endif	// _PACKAGE__MANAGER__PRIVATE__PACKAGE_MANAGER_H_

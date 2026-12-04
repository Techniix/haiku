/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "RengaBoundaryChoices.h"

#include <Alert.h>
#include <Autolock.h>
#include <Catalog.h>
#include <Locker.h>
#include <package/PackageInfo.h>
#include <package/PackageInfoSet.h>
#include <package/PackageRoster.h>
#include <package/manager/RengaBoundary.h>


#include "Logger.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "RengaBoundaryChoices"


static BLocker sLock("renga boundary choices");
static BStringList sModelRengaNames;
static bool sModelRengaNamesSet = false;
static BString sError;
static BString sHarnessAnswer;
static BString sQuestion;
static BStringList sResultLines;
static BStringList sPairs;
static BString sRestorePoint;
static bool sDone = false;


/*static*/ bool
RengaBoundaryChoices::Ask(const BString& title, const BString& text,
	const BString& yesLabel)
{
	{
		BAutolock locker(sLock);
		if (!sHarnessAnswer.IsEmpty()) {
			sQuestion = text;
			if (sHarnessAnswer != "wait") {
				bool yes = sHarnessAnswer == "replace";
				HDINFO("renga boundary (harness): asked \"%s\", answered %s",
					text.String(), yes ? "replace" : "cancel");
				return yes;
			}
		}
	}
	// harness "wait": the test answers later (ResumeHarness()), at most
	// five minutes
	for (int32 i = 0; i < 1500; i++) {
		{
			BAutolock locker(sLock);
			if (sHarnessAnswer.IsEmpty())
				break;
			if (sHarnessAnswer != "wait") {
				bool yes = sHarnessAnswer == "replace";
				HDINFO("renga boundary (harness): asked \"%s\", answered %s "
					"later", text.String(), yes ? "replace" : "cancel");
				return yes;
			}
		}
		snooze(200000);
	}
	{
		BAutolock locker(sLock);
		if (!sHarnessAnswer.IsEmpty())
			return false;
	}

	BAlert* alert = new(std::nothrow) BAlert(title.String(), text.String(),
		yesLabel.String(), B_TRANSLATE("Cancel"), NULL, B_WIDTH_FROM_LABEL,
		B_WARNING_ALERT);
	if (alert == NULL)
		return false;
	alert->SetShortcut(1, B_ESCAPE);
		// the last button, Cancel, is the default
	return alert->Go() == 0;
}


/*static*/ BStringList
RengaBoundaryChoices::RengaPackageNames()
{
	using BPackageKit::BPrivate::RengaBoundary;

	BStringList names;
	RengaBoundary::ReadSystemPackageNames(names);
	BPackageKit::BPackageInstallationLocation locations[] = {
		BPackageKit::B_PACKAGE_INSTALLATION_LOCATION_SYSTEM,
		BPackageKit::B_PACKAGE_INSTALLATION_LOCATION_HOME };
	for (size_t i = 0; i < sizeof(locations) / sizeof(locations[0]); i++) {
		BPackageKit::BPackageInfoSet packages;
		if (BPackageKit::BPackageRoster().GetActivePackages(locations[i],
				packages) != B_OK) {
			continue;
		}
		BPackageKit::BPackageInfoSet::Iterator it = packages.GetIterator();
		while (const BPackageKit::BPackageInfo* info = it.Next()) {
			if (RengaBoundary::IsRengaPackage(*info)
				&& !names.HasString(info->Name())) {
				names.Add(info->Name());
			}
		}
	}
	return names;
}


/*static*/ void
RengaBoundaryChoices::SetModelRengaNames(const BStringList& names)
{
	BAutolock locker(sLock);
	sModelRengaNames = names;
	sModelRengaNamesSet = true;
}


/*static*/ bool
RengaBoundaryChoices::IsModelRengaName(const BString& name)
{
	{
		BAutolock locker(sLock);
		if (sModelRengaNamesSet)
			return sModelRengaNames.HasString(name);
	}
	SetModelRengaNames(RengaPackageNames());
	BAutolock locker(sLock);
	return sModelRengaNames.HasString(name);
}


/*static*/ void
RengaBoundaryChoices::SetHarnessAnswer(const BString& answer)
{
	BAutolock locker(sLock);
	sHarnessAnswer = answer;
	sQuestion = "";
	sResultLines.MakeEmpty();
	sPairs.MakeEmpty();
	sRestorePoint = "";
	sError = "";
	sDone = false;
}


/*static*/ void
RengaBoundaryChoices::ResumeHarness(const BString& answer)
{
	BAutolock locker(sLock);
	sHarnessAnswer = answer;
}


/*static*/ bool
RengaBoundaryChoices::HasHarnessAnswer()
{
	BAutolock locker(sLock);
	return !sHarnessAnswer.IsEmpty();
}


/*static*/ void
RengaBoundaryChoices::RecordResultLines(const BStringList& lines)
{
	BAutolock locker(sLock);
	sResultLines = lines;
}


/*static*/ void
RengaBoundaryChoices::RecordPairs(const BStringList& pairs)
{
	BAutolock locker(sLock);
	sPairs = pairs;
}


/*static*/ void
RengaBoundaryChoices::RecordRestorePoint(const BString& text)
{
	BAutolock locker(sLock);
	sRestorePoint = text;
}


/*static*/ void
RengaBoundaryChoices::RecordError(const BString& text)
{
	BAutolock locker(sLock);
	sError = text;
}


/*static*/ void
RengaBoundaryChoices::RecordDone()
{
	BAutolock locker(sLock);
	if (!sHarnessAnswer.IsEmpty())
		sDone = true;
}


/*static*/ void
RengaBoundaryChoices::HarnessReport(BMessage& reply)
{
	BAutolock locker(sLock);
	reply.AddBool("boundary_done", sDone);
	reply.AddString("boundary_question", sQuestion);
	for (int32 i = 0; i < sResultLines.CountStrings(); i++)
		reply.AddString("boundary_result_line", sResultLines.StringAt(i));
	for (int32 i = 0; i < sPairs.CountStrings(); i++)
		reply.AddString("boundary_pair", sPairs.StringAt(i));
	reply.AddString("boundary_restore_point", sRestorePoint);
	reply.AddString("boundary_error", sError);
}

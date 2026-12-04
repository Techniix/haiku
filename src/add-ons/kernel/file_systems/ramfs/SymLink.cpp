/*
 * Copyright 2007, Ingo Weinhold, ingo_weinhold@gmx.de.
 * All rights reserved. Distributed under the terms of the MIT license.
 */

#include <limits.h>

#include "AllocationInfo.h"
#include "DebugSupport.h"
#include "SizeIndex.h"
#include "SymLink.h"
#include "Volume.h"

// constructor
SymLink::SymLink(Volume *volume)
	: Node(volume, NODE_TYPE_SYMLINK),
	  fLinkedPath(),
	  fCharged(0)
{
}

// destructor
SymLink::~SymLink()
{
	GetVolume()->UnchargeData(fCharged);
}

// SetSize
status_t
SymLink::SetSize(off_t newSize)
{
	// (Renga, R3b review: a negative size is B_BAD_VALUE here, so the refund
	// below never exceeds fCharged; ramfs_write_stat() refuses it first)
	status_t error = (newSize >= 0 && newSize < PATH_MAX ? B_OK : B_BAD_VALUE);
	int32 oldSize = GetLinkedPathLength();
	if (error == B_OK && newSize < oldSize) {
		fLinkedPath.Truncate(newSize);
		// Renga (R3b security review): the bytes given up
		GetVolume()->UnchargeData(fCharged - newSize);
		fCharged = newSize;
		MarkModified(B_STAT_SIZE);
		// update the size index
		if (SizeIndex *index = GetVolume()->GetSizeIndex())
			index->Changed(this, oldSize);
	}
	return error;
}

// GetSize
off_t
SymLink::GetSize() const
{
	return GetLinkedPathLength();
}

// SetLinkedPath
status_t
SymLink::SetLinkedPath(const char *path)
{
	int32 oldLen = GetLinkedPathLength();
	int32 len = strnlen(path, PATH_MAX - 1);
	// Renga (batch 17, R3b security review): the target is kernel memory
	// up to PATH_MAX; it counts against the volume's limits, by its length
	// (the node itself is charged by Volume::NodeAdded() as before)
	if (len > fCharged) {
		status_t error = GetVolume()->ChargeMeta(len - fCharged);
		if (error != B_OK)
			return error;
	}
	if (!fLinkedPath.SetTo(path, len)) {
		if (len > fCharged)
			GetVolume()->UnchargeData(len - fCharged);
		RETURN_ERROR(B_NO_MEMORY);
	}
	if (len < fCharged)
		GetVolume()->UnchargeData(fCharged - len);
	fCharged = len;
	MarkModified(B_STAT_MODIFICATION_TIME);
	// update the size index, if necessary
	if (len != oldLen) {
		MarkModified(B_STAT_SIZE);

		if (SizeIndex *index = GetVolume()->GetSizeIndex())
			index->Changed(this, oldLen);
	}
	return B_OK;
}

// GetAllocationInfo
void
SymLink::GetAllocationInfo(AllocationInfo &info)
{
	info.AddSymLinkAllocation(GetSize());
}


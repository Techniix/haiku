/*
 * Copyright 2023, Jérôme Duval, jerome.duval@gmail.com.
 * Distributed under the terms of the MIT License.
 */


#include <new>
#include <stddef.h>

#include <driver_settings.h>
#include <graphic_driver.h>

#include <lock.h>
#include <virtio.h>
#include <virtio_info.h>

#include <util/AutoLock.h>

#include <debug.h>

#include "viogpu.h"


#define VIRTIO_GPU_DRIVER_MODULE_NAME "drivers/graphics/virtio_gpu/driver_v1"
#define VIRTIO_GPU_DEVICE_MODULE_NAME "drivers/graphics/virtio_gpu/device_v1"
#define VIRTIO_GPU_DEVICE_ID_GENERATOR	"virtio_gpu/device_id"


typedef struct {
	int						resourceId;
	uint32					framebufferWidth;
	uint32					framebufferHeight;
	area_id					framebufferArea;
	addr_t					framebuffer;
	size_t					framebufferSize;
	uint32					width;
	uint32					height;
	int						flippedResource;
		// Renga (GPU item step 3b): an imported buffer on screen instead
		// of the frame buffer, 0 for none
} virtio_gpu_display_info;


// Renga (GPU item step 3b): an area of app_server's shown without a copy
#define VIRTIO_GPU_MAX_IMPORTS		64
#define VIRTIO_GPU_IMPORT_FIRST_ID	0x10000
#define VIRTIO_GPU_MAX_IMPORTED		(512 * 1024 * 1024)
	// bytes locked for imports at most

typedef struct {
	int32					resource;		// 0: a free slot
	team_id					team;
	void*					address;		// locked while imported
	size_t					size;
	uint32					width;
	uint32					height;
} virtio_gpu_import;


typedef struct {
	device_node*			node;
	::virtio_device			virtio_device;
	virtio_device_interface*	virtio;

	uint64 					features;

	::virtio_queue			controlQueue;
	mutex					commandLock;
	area_id					commandArea;
	addr_t					commandBuffer;
	phys_addr_t				commandPhysAddr;
	sem_id					commandDone;
	uint64					fenceId;

	::virtio_queue			cursorQueue;

	virtio_gpu_display_info*	displayInfo[VIRTIO_GPU_MAX_SCANOUTS];

	thread_id				updateThread;
	bool					updateThreadRunning;
	sem_id					vblankSem;

	area_id					sharedArea;
	virtio_gpu_shared_info* sharedInfo;

	virtio_gpu_import		imports[VIRTIO_GPU_MAX_IMPORTS];
	int32					nextImportId;
	size_t					importedSize;
	team_id					presentTeam;
		// the team of the first open (app_server): the only one that may
		// import and flip; 0 for none
	int32					openCount;
		// Renga: only the first open sets the device up, only the last
		// close takes it down (an accelerant clone's open and close used
		// to reset it, and stop the frame buffer's updates)
} virtio_gpu_driver_info;


typedef struct {
	virtio_gpu_driver_info*		info;
	team_id						team;		// Renga: of the open
	bool						last;		// Renga: the last one closed
} virtio_gpu_handle;



#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <fs/devfs.h>
#include <team.h>

#define ROUND_TO_PAGE_SIZE(x) (((x) + (B_PAGE_SIZE) - 1) & ~((B_PAGE_SIZE) - 1))


#define DEVICE_NAME				"virtio_gpu"
#define ACCELERANT_NAME	"virtio_gpu.accelerant"
//#define TRACE_VIRTIO_GPU
#ifdef TRACE_VIRTIO_GPU
#	define TRACE(x...) dprintf(DEVICE_NAME ": " x)
#else
#	define TRACE(x...) ;
#endif
#define ERROR(x...)			dprintf("\33[33m" DEVICE_NAME ":\33[0m " x)
#define CALLED() 			TRACE("CALLED %s\n", __PRETTY_FUNCTION__)


static device_manager_info* sDeviceManager;


static void virtio_gpu_vqwait(void* driverCookie, void* cookie);


const char*
get_feature_name(uint64 feature)
{
	switch (feature) {
		case VIRTIO_GPU_F_VIRGL:
			return "virgl";
		case VIRTIO_GPU_F_EDID:
			return "edid";
		case VIRTIO_GPU_F_RESOURCE_UUID:
			return "res_uuid";
		case VIRTIO_GPU_F_RESOURCE_BLOB:
			return "res_blob";
	}
	return NULL;
}


static status_t
virtio_gpu_drain_queues(virtio_gpu_driver_info* info)
{
	while (info->virtio->queue_dequeue(info->controlQueue, NULL, NULL))
		;

	while (info->virtio->queue_dequeue(info->cursorQueue, NULL, NULL))
		;

	return B_OK;
}


status_t
virtio_gpu_send_cmd(virtio_gpu_driver_info* info, void *cmd, size_t cmdSize, void *response,
    size_t responseSize)
{
	struct virtio_gpu_ctrl_hdr *hdr = (struct virtio_gpu_ctrl_hdr *)info->commandBuffer;
	struct virtio_gpu_ctrl_hdr *responseHdr = (struct virtio_gpu_ctrl_hdr *)response;

	memcpy((void*)info->commandBuffer, cmd, cmdSize);
	memset((void*)(info->commandBuffer + cmdSize), 0, responseSize);
	hdr->flags |= VIRTIO_GPU_FLAG_FENCE;
	hdr->fence_id = ++info->fenceId;

	physical_entry entries[] {
		{ info->commandPhysAddr, cmdSize },
		{ info->commandPhysAddr + cmdSize, responseSize },
	};
	if (!info->virtio->queue_is_empty(info->controlQueue))
		return B_ERROR;

	status_t status = info->virtio->queue_request_v(info->controlQueue, entries, 1, 1, NULL);
	if (status != B_OK)
		return status;

	acquire_sem(info->commandDone);

	while (!info->virtio->queue_dequeue(info->controlQueue, NULL, NULL))
		spin(10);

	memcpy(response, (void*)(info->commandBuffer + cmdSize), responseSize);

	if (responseHdr->fence_id != info->fenceId) {
		ERROR("response fence id not right\n");
	}
	return B_OK;
}


/*!	Renga (GPU item step 3b): as virtio_gpu_send_cmd(), with \a extraSize
	bytes at the physical address \a extra after the command (the device
	reads the request across its descriptors): a backing list longer than
	the command page.
*/
static status_t
virtio_gpu_send_cmd_extra(virtio_gpu_driver_info* info, void* cmd,
	size_t cmdSize, phys_addr_t extra, size_t extraSize, void* response,
	size_t responseSize)
{
	struct virtio_gpu_ctrl_hdr* hdr
		= (struct virtio_gpu_ctrl_hdr*)info->commandBuffer;
	struct virtio_gpu_ctrl_hdr* responseHdr
		= (struct virtio_gpu_ctrl_hdr*)response;

	memcpy((void*)info->commandBuffer, cmd, cmdSize);
	memset((void*)(info->commandBuffer + cmdSize), 0, responseSize);
	hdr->flags |= VIRTIO_GPU_FLAG_FENCE;
	hdr->fence_id = ++info->fenceId;

	physical_entry entries[] {
		{ info->commandPhysAddr, cmdSize },
		{ extra, extraSize },
		{ info->commandPhysAddr + cmdSize, responseSize },
	};
	if (!info->virtio->queue_is_empty(info->controlQueue))
		return B_ERROR;

	status_t status = info->virtio->queue_request_v(info->controlQueue,
		entries, 2, 1, NULL);
	if (status != B_OK)
		return status;

	acquire_sem(info->commandDone);

	while (!info->virtio->queue_dequeue(info->controlQueue, NULL, NULL))
		spin(10);

	memcpy(response, (void*)(info->commandBuffer + cmdSize), responseSize);
	if (responseHdr->fence_id != info->fenceId)
		ERROR("response fence id not right\n");
	return B_OK;
}


status_t
virtio_gpu_get_display_info(virtio_gpu_driver_info* info)
{
	CALLED();
	struct virtio_gpu_ctrl_hdr hdr = {};
	struct virtio_gpu_resp_display_info displayInfo = {};

	hdr.type = VIRTIO_GPU_CMD_GET_DISPLAY_INFO;

	virtio_gpu_send_cmd(info, &hdr, sizeof(hdr), &displayInfo, sizeof(displayInfo));

	if (displayInfo.hdr.type != VIRTIO_GPU_RESP_OK_DISPLAY_INFO) {
		ERROR("failed getting display info\n");
		return B_ERROR;
	}

	bool anyPmodeEnabled = false;

	// Renga (batch 6): "all_outputs true" in the virtio_gpu driver settings
	// counts every scanout the device has as a display, also those the
	// host has not enabled (QEMU without a window enables only the first
	// one). For several-screen tests in a headless virtual machine; off by
	// default, as before.
	uint32 scanouts = 0;
	void* settings = load_driver_settings("virtio_gpu");
	bool allOutputs = settings != NULL && get_driver_boolean_parameter(
		settings, "all_outputs", false, true);
	unload_driver_settings(settings);
	if (allOutputs) {
		info->virtio->read_device_config(info->virtio_device,
			offsetof(struct virtio_gpu_config, num_scanouts), &scanouts,
			sizeof(scanouts));
		if (scanouts > VIRTIO_GPU_MAX_SCANOUTS)
			scanouts = VIRTIO_GPU_MAX_SCANOUTS;
		for (uint32 i = 1; i < scanouts; i++) {
			if (displayInfo.pmodes[i].enabled)
				continue;
			displayInfo.pmodes[i].enabled = 1;
			if (displayInfo.pmodes[i].r.width == 0
				|| displayInfo.pmodes[i].r.height == 0) {
				displayInfo.pmodes[i].r.width = displayInfo.pmodes[0].r.width;
				displayInfo.pmodes[i].r.height
					= displayInfo.pmodes[0].r.height;
			}
			dprintf(DEVICE_NAME ": scanout %" B_PRIu32 " counted as a "
				"display (all_outputs)\n", i);
		}
	}

	for(int i = 0; i < VIRTIO_GPU_MAX_SCANOUTS; i++) {
		if (anyPmodeEnabled == false)
			anyPmodeEnabled = displayInfo.pmodes[i].enabled;

		if (!displayInfo.pmodes[i].enabled) {
			if (info->displayInfo[i] != NULL) {
				free(info->displayInfo[i]);
				info->displayInfo[i] = NULL;
			}
			continue;
		}

		if (displayInfo.pmodes[i].enabled && info->displayInfo[i] == NULL) {
			info->displayInfo[i] = (virtio_gpu_display_info*)malloc(sizeof(virtio_gpu_display_info));
			if (info->displayInfo[i] == NULL) {
				return B_NO_MEMORY;
			}
			TRACE("enabled and allocated");
			// Renga (GPU item step 3b): every field starts at 0 (none
			// flipped)
			memset(info->displayInfo[i], 0, sizeof(virtio_gpu_display_info));
			info->displayInfo[i]->framebufferArea = -1;
		}

		info->displayInfo[i]->width = displayInfo.pmodes[i].r.width;
		info->displayInfo[i]->height = displayInfo.pmodes[i].r.height;
		TRACE("get_display_info width %" B_PRIu32 " height %" B_PRIu32 "\n",
			info->displayInfo[i]->width, info->displayInfo[i]->height);
	}

	if (!anyPmodeEnabled) {
		ERROR("all pmodes are disabled\n");
		return B_BAD_VALUE;
	}

	return B_OK;
}


status_t
virtio_gpu_get_edids(virtio_gpu_driver_info* info, int scanout)
{
	CALLED();
	struct virtio_gpu_cmd_get_edid getEdid = {};
	struct virtio_gpu_resp_edid response = {};
	getEdid.hdr.type = VIRTIO_GPU_CMD_GET_EDID;
	getEdid.scanout = scanout;

	virtio_gpu_send_cmd(info, &getEdid, sizeof(getEdid), &response, sizeof(response));

	if (response.hdr.type != VIRTIO_GPU_RESP_OK_EDID) {
		ERROR("failed getting edids %d\n", response.hdr.type);
		return B_ERROR;
	}

	info->sharedInfo->display_info[scanout].has_edid = true;
	memcpy(&info->sharedInfo->display_info[scanout].edid_raw, response.edid, sizeof(edid1_raw));
	TRACE("virtio_gpu_get_edids success\n");

	return B_OK;
}


status_t
virtio_gpu_create_2d(virtio_gpu_driver_info* info, int resourceId, int width, int height)
{
	CALLED();
	struct virtio_gpu_resource_create_2d resource = {};
	struct virtio_gpu_ctrl_hdr response = {};

	resource.hdr.type = VIRTIO_GPU_CMD_RESOURCE_CREATE_2D;
	resource.resource_id = resourceId;
#if __HAIKU_BIG_ENDIAN
	resource.format = VIRTIO_GPU_FORMAT_X8R8G8B8_UNORM;
#else
	resource.format = VIRTIO_GPU_FORMAT_B8G8R8X8_UNORM;
#endif
	resource.width = width;
	resource.height = height;

	virtio_gpu_send_cmd(info, &resource, sizeof(resource), &response, sizeof(response));

	if (response.type != VIRTIO_GPU_RESP_OK_NODATA) {
		ERROR("viogpu_create_2d: failed %d\n", response.type);
		return B_ERROR;
	}

	return B_OK;
}


status_t
virtio_gpu_unref(virtio_gpu_driver_info* info, int resourceId)
{
	CALLED();
	struct virtio_gpu_resource_unref resource = {};
	struct virtio_gpu_ctrl_hdr response = {};

	resource.hdr.type = VIRTIO_GPU_CMD_RESOURCE_UNREF;
	resource.resource_id = resourceId;

	virtio_gpu_send_cmd(info, &resource, sizeof(resource), &response, sizeof(response));

	if (response.type != VIRTIO_GPU_RESP_OK_NODATA) {
		ERROR("virtio_gpu_unref: failed %d\n", response.type);
		return B_ERROR;
	}

	return B_OK;
}


status_t
virtio_gpu_attach_backing(virtio_gpu_driver_info* info, int scanout, int resourceId)
{
	CALLED();
	struct virtio_gpu_resource_attach_backing_entries {
		struct virtio_gpu_resource_attach_backing backing;
		struct virtio_gpu_mem_entry entries[16];
	} _PACKED backing = {};
	struct virtio_gpu_ctrl_hdr response = {};

	physical_entry entries[16] = {};
	status_t status = get_memory_map((void*)info->displayInfo[scanout]->framebuffer,
		info->displayInfo[scanout]->framebufferSize, entries, 16);
	if (status != B_OK) {
		ERROR("virtio_gpu_attach_backing get_memory_map failed: %s\n", strerror(status));
		return status;
	}

	backing.backing.hdr.type = VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING;
	backing.backing.resource_id = resourceId;
	for (int i = 0; i < 16; i++) {
		if (entries[i].size == 0)
			break;
		TRACE("virtio_gpu_attach_backing %d %" B_PRIxPHYSADDR " %" B_PRIxPHYSADDR "\n", i,
			entries[i].address, entries[i].size);
		backing.entries[i].addr = entries[i].address;
		backing.entries[i].length = entries[i].size;
		backing.backing.nr_entries++;
	}

	virtio_gpu_send_cmd(info, &backing, sizeof(backing), &response, sizeof(response));

	if (response.type != VIRTIO_GPU_RESP_OK_NODATA) {
		ERROR("virtio_gpu_attach_backing failed: %d\n", response.type);
		return B_ERROR;
	}

	return B_OK;
}


status_t
virtio_gpu_detach_backing(virtio_gpu_driver_info* info, int resourceId)
{
	CALLED();
	struct virtio_gpu_resource_detach_backing backing = {};
	struct virtio_gpu_ctrl_hdr response = {};

	backing.hdr.type = VIRTIO_GPU_CMD_RESOURCE_DETACH_BACKING;
	backing.resource_id = resourceId;

	virtio_gpu_send_cmd(info, &backing, sizeof(backing), &response, sizeof(response));

	if (response.type != VIRTIO_GPU_RESP_OK_NODATA) {
		ERROR("virtio_gpu_detach_backing failed: %d\n", response.type);
		return B_ERROR;
	}

	return B_OK;
}


status_t
virtio_gpu_set_scanout(virtio_gpu_driver_info* info, int scanoutId, int resourceId,
    uint32 width, uint32 height)
{
	CALLED();
	struct virtio_gpu_set_scanout set_scanout = {};
	struct virtio_gpu_ctrl_hdr response = {};

	set_scanout.hdr.type = VIRTIO_GPU_CMD_SET_SCANOUT;
	set_scanout.scanout_id = scanoutId;
	set_scanout.resource_id = resourceId;
	set_scanout.r.width = width;
	set_scanout.r.height = height;

	virtio_gpu_send_cmd(info, &set_scanout, sizeof(set_scanout), &response, sizeof(response));

	if (response.type != VIRTIO_GPU_RESP_OK_NODATA) {
		ERROR("virtio_gpu_set_scanout failed %d\n", response.type);
		return B_ERROR;
	}

	return B_OK;
}


status_t
virtio_gpu_transfer_to_host_2d(virtio_gpu_driver_info* info, int resourceId,
    uint32 width, uint32 height)
{
	struct virtio_gpu_transfer_to_host_2d transferToHost = {};
	struct virtio_gpu_ctrl_hdr response = {};

	transferToHost.hdr.type = VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D;
	transferToHost.resource_id = resourceId;
	transferToHost.r.width = width;
	transferToHost.r.height = height;

	virtio_gpu_send_cmd(info, &transferToHost, sizeof(transferToHost), &response,
		sizeof(response));

	if (response.type != VIRTIO_GPU_RESP_OK_NODATA) {
		ERROR("virtio_gpu_transfer_to_host_2d failed %d\n", response.type);
		return B_ERROR;
	}

	return B_OK;
}


status_t
virtio_gpu_flush_resource(virtio_gpu_driver_info* info, int resourceId, uint32 width,
    uint32 height)
{
	struct virtio_gpu_resource_flush resourceFlush = {};
	struct virtio_gpu_ctrl_hdr response = {};

	resourceFlush.hdr.type = VIRTIO_GPU_CMD_RESOURCE_FLUSH;
	resourceFlush.resource_id = resourceId;
	resourceFlush.r.width = width;
	resourceFlush.r.height = height;

	virtio_gpu_send_cmd(info, &resourceFlush, sizeof(resourceFlush), &response, sizeof(response));

	if (response.type != VIRTIO_GPU_RESP_OK_NODATA) {
		ERROR("virtio_gpu_flush_resource failed %d\n", response.type);
		return B_ERROR;
	}

	return B_OK;
}


status_t
virtio_update_thread(void *arg)
{
	virtio_gpu_driver_info* info = (virtio_gpu_driver_info*)arg;

	while (info->updateThreadRunning) {
		bigtime_t start = system_time();
		MutexLocker commandLocker(&info->commandLock);
		for (int i = 0; i < VIRTIO_GPU_MAX_SCANOUTS; i++) {
			if (info->displayInfo[i] == NULL)
				continue;
			// Renga (GPU item step 3b): a flipped buffer was sent to the
			// host at its flip, and is not written while it is shown
			if (info->displayInfo[i]->flippedResource != 0)
				continue;
			virtio_gpu_transfer_to_host_2d(info, info->displayInfo[i]->resourceId,
				info->displayInfo[i]->width, info->displayInfo[i]->height);
			virtio_gpu_flush_resource(info, info->displayInfo[i]->resourceId,
				info->displayInfo[i]->width, info->displayInfo[i]->height);
		}
		commandLocker.Unlock();

		// Renga (M-30): the host shows what was just transferred; this is the
		// retrace for app_server's frame pacer and WaitForRetrace() users
		int32 count;
		if (info->vblankSem >= 0
			&& get_sem_count(info->vblankSem, &count) == B_OK && count < 0)
			release_sem_etc(info->vblankSem, -count, B_DO_NOT_RESCHEDULE);

		bigtime_t delay = system_time() - start;
		if (delay < 20000)
			snooze(20000 - delay);
	}
	return B_OK;
}


status_t
virtio_gpu_set_display_mode(virtio_gpu_driver_info* info, int scanout, display_mode *mode)
{
	CALLED();

	ASSERT(info->displayInfo[scanout] != NULL);
	virtio_gpu_display_info& displayInfo = *info->displayInfo[scanout];
	int newResourceId = displayInfo.resourceId + VIRTIO_GPU_MAX_SCANOUTS;

	// create framebuffer area
	TRACE("virtio_gpu_set_display_mode %" B_PRIu16 " %" B_PRIu16 "\n", mode->virtual_width,
		mode->virtual_height);

	status_t status = virtio_gpu_create_2d(info, newResourceId, mode->virtual_width, mode->virtual_height);
	if (status != B_OK)
		return status;

	status = virtio_gpu_attach_backing(info, scanout, newResourceId);
	if (status != B_OK)
		return status;

	status = virtio_gpu_unref(info, displayInfo.resourceId);
	if (status != B_OK)
		return status;

	displayInfo.resourceId = newResourceId;
	displayInfo.flippedResource = 0;
		// Renga (GPU item step 3b): a mode set shows the frame buffer
	displayInfo.width = mode->virtual_width;
	displayInfo.height = mode->virtual_height;

	status = virtio_gpu_set_scanout(info, scanout, 0, 0, 0);
	if (status != B_OK)
		return status;

	status = virtio_gpu_set_scanout(info, scanout, displayInfo.resourceId,
		displayInfo.width, displayInfo.height);
	if (status != B_OK)
		return status;

	status = virtio_gpu_transfer_to_host_2d(info, displayInfo.resourceId,
		displayInfo.width, displayInfo.height);
	if (status != B_OK)
		return status;

	status = virtio_gpu_flush_resource(info, displayInfo.resourceId,
		displayInfo.width, displayInfo.height);
	if (status != B_OK)
		return status;

	{
		virtio_gpu_shared_info& sharedInfo = *info->sharedInfo;
		sharedInfo.display_info[scanout].frame_buffer_area = displayInfo.framebufferArea;
		sharedInfo.display_info[scanout].frame_buffer = (uint8*)displayInfo.framebuffer;
		sharedInfo.display_info[scanout].bytes_per_row = displayInfo.width * 4;
		sharedInfo.display_info[scanout].current_mode.virtual_width = displayInfo.width;
		sharedInfo.display_info[scanout].current_mode.virtual_height = displayInfo.height;
		sharedInfo.display_info[scanout].current_mode.space = B_RGB32;
		sharedInfo.display_info[scanout].current_mode.timing = mode->timing;
	}

	return B_OK;
}


/*!	Renga (batch 6, <MultiHead.h> version 2): \a scanout off
	(VIRTIO_GPU_NO_SOURCE), back on its own frame buffer (\a source ==
	\a scanout), or showing the frame buffer of \a source (mirroring:
	the host scans out the same resource, so nothing is copied). The
	resource keeps its size; a mirror shows its top left part if its own
	display is smaller. Called with the command lock held.
*/
static status_t
virtio_gpu_set_scanout_source(virtio_gpu_driver_info* info, uint32 scanout,
	uint32 source)
{
	if (scanout >= VIRTIO_GPU_MAX_SCANOUTS || info->displayInfo[scanout] == NULL)
		return B_BAD_INDEX;
	if (source == VIRTIO_GPU_NO_SOURCE)
		return virtio_gpu_set_scanout(info, scanout, 0, 0, 0);
	if (source >= VIRTIO_GPU_MAX_SCANOUTS || info->displayInfo[source] == NULL)
		return B_BAD_INDEX;

	virtio_gpu_display_info& from = *info->displayInfo[source];
	status_t status = virtio_gpu_set_scanout(info, scanout, from.resourceId,
		from.width, from.height);
	if (status != B_OK)
		return status;
	return virtio_gpu_flush_resource(info, from.resourceId, from.width,
		from.height);
}


//	#pragma mark - Renga (GPU item step 3b): imported buffers


static virtio_gpu_import*
virtio_gpu_find_import(virtio_gpu_driver_info* info, int32 resource)
{
	for (int32 i = 0; i < VIRTIO_GPU_MAX_IMPORTS; i++) {
		if (resource != 0 && info->imports[i].resource == resource)
			return &info->imports[i];
	}
	return NULL;
}


/*!	A host resource backed by the pages of \a params' area, an area of the
	calling team (app_server's clone of a client buffer). The pages stay
	locked while it is imported. Called with the command lock held.
*/
static status_t
virtio_gpu_import_buffer(virtio_gpu_driver_info* info,
	virtio_gpu_import_buffer_params& params)
{
	if (params.width == 0 || params.height == 0 || params.width > 16384
		|| params.height > 16384 || params.bytes_per_row != params.width * 4
		|| (params.offset % 4) != 0) {
		return B_BAD_VALUE;
	}
	area_info area;
	if (get_area_info(params.area, &area) != B_OK)
		return B_BAD_VALUE;
	team_id team = team_get_current_team_id();
	if (area.team != team)
		return B_NOT_ALLOWED;
	uint64 size = (uint64)params.bytes_per_row * params.height;
	if (params.offset + size > area.size)
		return B_BAD_VALUE;
	if (info->importedSize + size > VIRTIO_GPU_MAX_IMPORTED)
		return B_NO_MEMORY;

	virtio_gpu_import* import = NULL;
	for (int32 i = 0; i < VIRTIO_GPU_MAX_IMPORTS; i++) {
		if (info->imports[i].resource == 0) {
			import = &info->imports[i];
			break;
		}
	}
	if (import == NULL)
		return B_NO_MEMORY;

	void* address = (uint8*)area.address + params.offset;
	status_t status = lock_memory_etc(team, address, size, 0);
	if (status != B_OK)
		return status;

	// the pages, in as few runs as they make
	uint32 maxRuns = size / B_PAGE_SIZE + 2;
	physical_entry* runs = (physical_entry*)malloc(
		sizeof(physical_entry) * maxRuns);
	uint32 count = maxRuns;
	if (runs == NULL)
		status = B_NO_MEMORY;
	else
		status = get_memory_map_etc(team, address, size, runs, &count);

	// the backing list, physically contiguous for the device
	virtio_gpu_mem_entry* list = NULL;
	area_id listArea = -1;
	size_t listSize = ROUND_TO_PAGE_SIZE(sizeof(virtio_gpu_mem_entry)
		* (count > 0 ? count : 1));
	if (status == B_OK) {
		listArea = create_area("virtio_gpu backing list", (void**)&list,
			B_ANY_KERNEL_ADDRESS, listSize, B_CONTIGUOUS,
			B_KERNEL_READ_AREA | B_KERNEL_WRITE_AREA);
		if (listArea < 0)
			status = listArea;
	}
	physical_entry listPhysical;
	if (status == B_OK)
		status = get_memory_map(list, B_PAGE_SIZE, &listPhysical, 1);

	int32 resource = 0;
	if (status == B_OK) {
		for (uint32 i = 0; i < count; i++) {
			list[i].addr = runs[i].address;
			list[i].length = runs[i].size;
			list[i].padding = 0;
		}
		if (info->nextImportId < VIRTIO_GPU_IMPORT_FIRST_ID)
			info->nextImportId = VIRTIO_GPU_IMPORT_FIRST_ID;
		resource = info->nextImportId++;
		status = virtio_gpu_create_2d(info, resource, params.width,
			params.height);
		if (status == B_OK) {
			struct virtio_gpu_resource_attach_backing backing = {};
			struct virtio_gpu_ctrl_hdr response = {};
			backing.hdr.type = VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING;
			backing.resource_id = resource;
			backing.nr_entries = count;
			status = virtio_gpu_send_cmd_extra(info, &backing,
				sizeof(backing), listPhysical.address,
				sizeof(virtio_gpu_mem_entry) * count, &response,
				sizeof(response));
			if (status == B_OK
				&& response.type != VIRTIO_GPU_RESP_OK_NODATA) {
				ERROR("import: attach backing failed: %d\n", response.type);
				status = B_ERROR;
			}
			if (status != B_OK)
				virtio_gpu_unref(info, resource);
		}
	}
	if (listArea >= 0)
		delete_area(listArea);
	free(runs);
	if (status != B_OK) {
		unlock_memory_etc(team, address, size, 0);
		return status;
	}

	info->importedSize += size;
	import->resource = resource;
	import->team = team;
	import->address = address;
	import->size = size;
	import->width = params.width;
	import->height = params.height;
	params.resource = resource;
	return B_OK;
}


//! Shows \a resource on \a scanout, 0: its frame buffer. Command lock held.
static status_t
virtio_gpu_flip(virtio_gpu_driver_info* info, uint32 scanout, int32 resource)
{
	if (scanout >= VIRTIO_GPU_MAX_SCANOUTS || info->displayInfo[scanout] == NULL)
		return B_BAD_INDEX;
	virtio_gpu_display_info& display = *info->displayInfo[scanout];
	if (resource == 0) {
		status_t status = virtio_gpu_set_scanout(info, scanout,
			display.resourceId, display.width, display.height);
		display.flippedResource = 0;
		if (status != B_OK)
			return status;
		virtio_gpu_transfer_to_host_2d(info, display.resourceId,
			display.width, display.height);
		return virtio_gpu_flush_resource(info, display.resourceId,
			display.width, display.height);
	}
	virtio_gpu_import* import = virtio_gpu_find_import(info, resource);
	if (import == NULL)
		return B_BAD_VALUE;
	status_t status = virtio_gpu_transfer_to_host_2d(info, resource,
		import->width, import->height);
	if (status == B_OK) {
		status = virtio_gpu_set_scanout(info, scanout, resource,
			import->width, import->height);
	}
	if (status == B_OK) {
		status = virtio_gpu_flush_resource(info, resource, import->width,
			import->height);
	}
	if (status == B_OK)
		display.flippedResource = resource;
	return status;
}


//! Gives an imported buffer back (off any scanout first). Command lock held.
static status_t
virtio_gpu_release_buffer(virtio_gpu_driver_info* info, int32 resource)
{
	virtio_gpu_import* import = virtio_gpu_find_import(info, resource);
	if (import == NULL)
		return B_BAD_VALUE;
	for (uint32 i = 0; i < VIRTIO_GPU_MAX_SCANOUTS; i++) {
		if (info->displayInfo[i] != NULL
			&& info->displayInfo[i]->flippedResource == resource) {
			virtio_gpu_flip(info, i, 0);
		}
	}
	virtio_gpu_detach_backing(info, resource);
	virtio_gpu_unref(info, resource);
	unlock_memory_etc(import->team, import->address, import->size, 0);
	info->importedSize -= import->size;
	import->resource = 0;
	return B_OK;
}


//	#pragma mark - device module API


static status_t
virtio_gpu_init_device(void* _info, void** _cookie)
{
	CALLED();
	virtio_gpu_driver_info* info = (virtio_gpu_driver_info*)_info;

	device_node* parent = sDeviceManager->get_parent_node(info->node);
	sDeviceManager->get_driver(parent, (driver_module_info**)&info->virtio,
		(void**)&info->virtio_device);
	sDeviceManager->put_node(parent);

	info->virtio->negotiate_features(info->virtio_device, VIRTIO_GPU_F_EDID,
		 &info->features, &get_feature_name);

	// TODO read config

	// Setup queues
	::virtio_queue virtioQueues[2];
	status_t status = info->virtio->alloc_queues(info->virtio_device, 2,
		virtioQueues, NULL);
	if (status != B_OK) {
		ERROR("queue allocation failed (%s)\n", strerror(status));
		return status;
	}

	info->controlQueue = virtioQueues[0];
	info->cursorQueue = virtioQueues[1];

	// create command buffer area
	info->commandArea = create_area("virtiogpu command buffer", (void**)&info->commandBuffer,
		B_ANY_KERNEL_BLOCK_ADDRESS, B_PAGE_SIZE,
		B_FULL_LOCK, B_KERNEL_READ_AREA | B_KERNEL_WRITE_AREA);
	if (info->commandArea < B_OK) {
		status = info->commandArea;
		goto err1;
	}

	physical_entry entry;
	status = get_memory_map((void*)info->commandBuffer, B_PAGE_SIZE, &entry, 1);
	if (status != B_OK)
		goto err2;

	info->commandPhysAddr = entry.address;
	mutex_init(&info->commandLock, "virtiogpu command lock");

	// Setup interrupt
	status = info->virtio->setup_interrupt(info->virtio_device, NULL, info);
	if (status != B_OK) {
		ERROR("interrupt setup failed (%s)\n", strerror(status));
		goto err3;
	}

	status = info->virtio->queue_setup_interrupt(info->controlQueue,
		virtio_gpu_vqwait, info);
	if (status != B_OK) {
		ERROR("queue interrupt setup failed (%s)\n", strerror(status));
		goto err3;
	}

	*_cookie = info;
	return B_OK;

err3:
	mutex_destroy(&info->commandLock);
err2:
	delete_area(info->commandArea);
err1:
	return status;
}


static void
virtio_gpu_uninit_device(void* _cookie)
{
	CALLED();
	virtio_gpu_driver_info* info = (virtio_gpu_driver_info*)_cookie;

	info->virtio->free_interrupts(info->virtio_device);

	mutex_destroy(&info->commandLock);

	delete_area(info->commandArea);
	info->commandArea = -1;
	info->virtio->free_queues(info->virtio_device);
}


static status_t
virtio_gpu_open(void* _info, const char* path, int openMode, void** _cookie)
{
	CALLED();
	virtio_gpu_driver_info* info = (virtio_gpu_driver_info*)_info;
	status_t status;
	size_t sharedSize = (sizeof(virtio_gpu_shared_info) + 7) & ~7;
	MutexLocker commandLocker;

	virtio_gpu_handle* handle = (virtio_gpu_handle*)malloc(
		sizeof(virtio_gpu_handle));
	if (handle == NULL)
		return B_NO_MEMORY;
	handle->info = info;
	handle->team = team_get_current_team_id();
	handle->last = false;
	if (atomic_add(&info->openCount, 1) > 0) {
		// Renga: set up by the first open (an app_server started again
		// while a clone kept it open presents from now on)
		if (info->presentTeam == 0)
			info->presentTeam = handle->team;
		*_cookie = handle;
		return B_OK;
	}

	info->vblankSem = -1;
	info->commandDone = create_sem(1, "virtio_gpu_command");
	if (info->commandDone < B_OK)
		goto error;

	for (int i = 0; i < VIRTIO_GPU_MAX_SCANOUTS; i++)
		info->displayInfo[i] = NULL;

	info->sharedArea = -1;
	info->sharedArea = create_area("virtio_gpu shared info", (void**)&info->sharedInfo,
		B_ANY_KERNEL_ADDRESS, ROUND_TO_PAGE_SIZE(sharedSize), B_FULL_LOCK,
		B_KERNEL_READ_AREA | B_KERNEL_WRITE_AREA | B_CLONEABLE_AREA);
	if (info->sharedArea < 0)
		goto error;
	memset(info->sharedInfo, 0, sizeof(virtio_gpu_shared_info));

	// Renga (M-30): the retrace semaphore, see virtio_update_thread()
	// owned by the team that opens the device (app_server), as userland
	// cannot acquire kernel semaphores (as intel_extreme does)
	info->vblankSem = create_sem(0, "virtio_gpu retrace");
	if (info->vblankSem >= 0) {
		thread_info threadInfo;
		if (get_thread_info(find_thread(NULL), &threadInfo) != B_OK
			|| set_sem_owner(info->vblankSem, threadInfo.team) != B_OK) {
			delete_sem(info->vblankSem);
			info->vblankSem = -1;
		}
	}
	info->sharedInfo->vblank_sem = info->vblankSem;

	commandLocker.SetTo(&info->commandLock, false, true);

	status = virtio_gpu_get_display_info(info);
	if (status != B_OK)
		goto error;

	for (int i = 0; i < VIRTIO_GPU_MAX_SCANOUTS; i++) {
		if (info->displayInfo[i] == NULL)
			continue;

		if ((info->features & VIRTIO_GPU_F_EDID) != 0)
			virtio_gpu_get_edids(info, i);

		virtio_gpu_display_info& displayInfo = *info->displayInfo[i];
		// so we can fit every mode
		displayInfo.framebufferWidth = 3240;
		displayInfo.framebufferHeight = 2160;

		// create framebuffer area
		displayInfo.framebufferSize =
			4 * displayInfo.framebufferWidth * displayInfo.framebufferHeight;
		displayInfo.framebufferArea = create_area("virtio_gpu framebuffer",
			(void**)&displayInfo.framebuffer,
			B_ANY_KERNEL_ADDRESS, displayInfo.framebufferSize,
			B_FULL_LOCK | B_CONTIGUOUS, B_READ_AREA | B_WRITE_AREA);
		if (displayInfo.framebufferArea < B_OK) {
			status = displayInfo.framebufferArea;
			goto error;
		}

		displayInfo.resourceId = 1 + i;
		status = virtio_gpu_create_2d(info, displayInfo.resourceId,
			displayInfo.width, displayInfo.height);
		if (status != B_OK)
			goto error;

		status = virtio_gpu_attach_backing(info, i, displayInfo.resourceId);
		if (status != B_OK)
			goto error;

		status = virtio_gpu_set_scanout(info, i, displayInfo.resourceId,
			displayInfo.width, displayInfo.height);
		if (status != B_OK)
			goto error;

		{
			virtio_gpu_shared_info& sharedInfo = *info->sharedInfo;
			sharedInfo.display_info[i].frame_buffer_area = displayInfo.framebufferArea;
			sharedInfo.display_info[i].frame_buffer = (uint8*)displayInfo.framebuffer;
			sharedInfo.display_info[i].bytes_per_row = displayInfo.width * 4;
			sharedInfo.display_info[i].current_mode.virtual_width = displayInfo.width;
			sharedInfo.display_info[i].current_mode.virtual_height = displayInfo.height;
			sharedInfo.display_info[i].current_mode.space = B_RGB32;
		}
	}
	info->updateThreadRunning = true;
	info->updateThread = spawn_kernel_thread(virtio_update_thread, "virtio_gpu update",
		B_DISPLAY_PRIORITY, info);
	if (info->updateThread < B_OK)
		goto error;
	resume_thread(info->updateThread);

	if (info->presentTeam == 0)
		info->presentTeam = handle->team;

	*_cookie = handle;
	return B_OK;

error:
	for (int i = 0; i < VIRTIO_GPU_MAX_SCANOUTS; i++) {
		// Renga: only the scanouts that have one
		if (info->displayInfo[i] == NULL)
			continue;
		delete_area(info->displayInfo[i]->framebufferArea);
		info->displayInfo[i]->framebufferArea = -1;
	}
	delete_area(info->sharedArea);
	info->sharedArea = -1;
	if (info->vblankSem >= 0)
		delete_sem(info->vblankSem);
	info->vblankSem = -1;
	delete_sem(info->commandDone);
	info->commandDone = -1;
	atomic_add(&info->openCount, -1);
	free(handle);
	return B_ERROR;
}


static status_t
virtio_gpu_close(void* cookie)
{
	virtio_gpu_handle* handle = (virtio_gpu_handle*)cookie;
	CALLED();

	virtio_gpu_driver_info* info = handle->info;
	handle->last = atomic_add(&info->openCount, -1) == 1;
	if (handle->team == info->presentTeam) {
		// Renga (GPU item step 3b): app_server's buffers go with it
		MutexLocker commandLocker(&info->commandLock);
		for (int32 i = 0; i < VIRTIO_GPU_MAX_IMPORTS; i++) {
			if (info->imports[i].resource != 0)
				virtio_gpu_release_buffer(info, info->imports[i].resource);
		}
		info->presentTeam = 0;
	}
	if (!handle->last)
		return B_OK;

	info->updateThreadRunning = false;
	delete_sem(info->commandDone);
	info->commandDone  = -1;

	return B_OK;
}


static status_t
virtio_gpu_free(void* cookie)
{
	CALLED();
	virtio_gpu_handle* handle = (virtio_gpu_handle*)cookie;
	if (!handle->last) {
		// Renga: the device stays set up for the other opens
		free(handle);
		return B_OK;
	}

	virtio_gpu_driver_info* info = handle->info;
	int32 result;
	wait_for_thread(info->updateThread, &result);
	info->updateThread = -1;
	if (info->vblankSem >= 0)
		delete_sem(info->vblankSem);
	info->vblankSem = -1;
	virtio_gpu_drain_queues(info);
	for (int i = 0; i < VIRTIO_GPU_MAX_SCANOUTS; i++) {
		// Renga: only the scanouts that have one
		if (info->displayInfo[i] == NULL)
			continue;
		delete_area(info->displayInfo[i]->framebufferArea);
		info->displayInfo[i]->framebufferArea = -1;
	}
	delete_area(info->sharedArea);
	info->sharedArea = -1;
	free(handle);
	return B_OK;
}


static void
virtio_gpu_vqwait(void* driverCookie, void* cookie)
{
	CALLED();
	virtio_gpu_driver_info* info = (virtio_gpu_driver_info*)cookie;

	release_sem_etc(info->commandDone, 1, B_DO_NOT_RESCHEDULE);
}


static status_t
virtio_gpu_read(void* cookie, off_t pos, void* buffer, size_t* _length)
{
	*_length = 0;
	return B_NOT_ALLOWED;
}


static status_t
virtio_gpu_write(void* cookie, off_t pos, const void* buffer,
	size_t* _length)
{
	*_length = 0;
	return B_NOT_ALLOWED;
}


static status_t
virtio_gpu_ioctl(void* cookie, uint32 op, void* buffer, size_t length)
{
	CALLED();
	virtio_gpu_handle* handle = (virtio_gpu_handle*)cookie;
	virtio_gpu_driver_info* info = handle->info;

	TRACE("ioctl(op = %" B_PRId32 ")\n", op);

	switch (op) {
		case B_GET_ACCELERANT_SIGNATURE:
			dprintf(DEVICE_NAME ": acc: %s\n", ACCELERANT_NAME);
			if (user_strlcpy((char*)buffer, ACCELERANT_NAME,
					B_FILE_NAME_LENGTH) < B_OK)
				return B_BAD_ADDRESS;

			return B_OK;

		case VIRTIO_GPU_GET_ENABLED_SCANOUTS:
		{
			if (length != sizeof(uint32))
				return B_BAD_VALUE;

			uint32 enabled = 0;
			for (int i = 0; i < VIRTIO_GPU_MAX_SCANOUTS; i++) {
				if (info->displayInfo[i] != NULL)
					enabled |= 1 << i;
			}
			return user_memcpy(buffer, &enabled, sizeof(enabled));
		}

		// needed to share data between kernel and accelerant
		case VIRTIO_GPU_GET_PRIVATE_DATA:
			return user_memcpy(buffer, &info->sharedArea, sizeof(area_id));

		case VIRTIO_GPU_SET_DISPLAY_MODE:
		{
			virtio_gpu_set_display_mode_params params;
			if (length != sizeof(params))
				return B_BAD_VALUE;

			if (user_memcpy(&params, buffer, sizeof(params)) != B_OK)
				return B_BAD_ADDRESS;

			MutexLocker commandLocker(&info->commandLock);

			return virtio_gpu_set_display_mode(info, params.scanout, &params.mode);
		}
		case VIRTIO_GPU_SET_SCANOUT_SOURCE:
		{
			virtio_gpu_set_scanout_source_params params;
			if (length != sizeof(params))
				return B_BAD_VALUE;
			if (user_memcpy(&params, buffer, sizeof(params)) != B_OK)
				return B_BAD_ADDRESS;

			MutexLocker commandLocker(&info->commandLock);
			return virtio_gpu_set_scanout_source(info, params.scanout,
				params.source);
		}

		// Renga (GPU item step 3b): <GpuPresent.h> for app_server only:
		// another team could pin memory and put its own pixels on screen
		case VIRTIO_GPU_IMPORT_BUFFER:
		case VIRTIO_GPU_RELEASE_BUFFER:
		case VIRTIO_GPU_FLIP:
			if (team_get_current_team_id() != info->presentTeam)
				return B_NOT_ALLOWED;
			break;
		default:
			break;
	}

	switch (op) {
		case VIRTIO_GPU_IMPORT_BUFFER:
		{
			virtio_gpu_import_buffer_params params;
			if (length != sizeof(params))
				return B_BAD_VALUE;
			if (user_memcpy(&params, buffer, sizeof(params)) != B_OK)
				return B_BAD_ADDRESS;
			MutexLocker commandLocker(&info->commandLock);
			status_t status = virtio_gpu_import_buffer(info, params);
			if (status != B_OK)
				return status;
			if (user_memcpy(buffer, &params, sizeof(params)) != B_OK) {
				virtio_gpu_release_buffer(info, params.resource);
				return B_BAD_ADDRESS;
			}
			return B_OK;
		}
		case VIRTIO_GPU_RELEASE_BUFFER:
		{
			int32 resource;
			if (length != sizeof(resource))
				return B_BAD_VALUE;
			if (user_memcpy(&resource, buffer, sizeof(resource)) != B_OK)
				return B_BAD_ADDRESS;
			MutexLocker commandLocker(&info->commandLock);
			return virtio_gpu_release_buffer(info, resource);
		}
		case VIRTIO_GPU_FLIP:
		{
			virtio_gpu_flip_params params;
			if (length != sizeof(params))
				return B_BAD_VALUE;
			if (user_memcpy(&params, buffer, sizeof(params)) != B_OK)
				return B_BAD_ADDRESS;
			MutexLocker commandLocker(&info->commandLock);
			return virtio_gpu_flip(info, params.scanout, params.resource);
		}
		default:
			ERROR("ioctl: unknown message %" B_PRIx32 "\n", op);
			break;
	}


	return B_DEV_INVALID_IOCTL;
}


//	#pragma mark - driver module API


static float
virtio_gpu_supports_device(device_node* parent)
{
	CALLED();
	const char* bus;
	uint16 deviceType;

	// make sure parent is really the Virtio bus manager
	if (sDeviceManager->get_attr_string(parent, B_DEVICE_BUS, &bus, false))
		return -1;

	if (strcmp(bus, "virtio"))
		return 0.0;

	// check whether it's really a Virtio GPU device
	if (sDeviceManager->get_attr_uint16(parent, VIRTIO_DEVICE_TYPE_ITEM,
			&deviceType, true) != B_OK || deviceType != VIRTIO_DEVICE_ID_GPU)
		return 0.0;

	TRACE("Virtio gpu device found!\n");

	return 0.6;
}


static status_t
virtio_gpu_register_device(device_node* node)
{
	CALLED();

	device_attr attrs[] = {
		{ B_DEVICE_PRETTY_NAME, B_STRING_TYPE, {.string = "Virtio GPU"} },
		{ NULL }
	};

	return sDeviceManager->register_node(node, VIRTIO_GPU_DRIVER_MODULE_NAME,
		attrs, NULL, NULL);
}


static status_t
virtio_gpu_init_driver(device_node* node, void** cookie)
{
	CALLED();

	virtio_gpu_driver_info* info = (virtio_gpu_driver_info*)malloc(
		sizeof(virtio_gpu_driver_info));
	if (info == NULL)
		return B_NO_MEMORY;

	memset(info, 0, sizeof(*info));

	for (int i = 0; i < VIRTIO_GPU_MAX_SCANOUTS; i++)
		info->displayInfo[i] = NULL;

	info->sharedArea = -1;

	info->node = node;

	*cookie = info;
	return B_OK;
}


static void
virtio_gpu_uninit_driver(void* _cookie)
{
	CALLED();
	virtio_gpu_driver_info* info = (virtio_gpu_driver_info*)_cookie;
	free(info);
}


static status_t
virtio_gpu_register_child_devices(void* _cookie)
{
	CALLED();
	virtio_gpu_driver_info* info = (virtio_gpu_driver_info*)_cookie;
	status_t status;

	int32 id = sDeviceManager->create_id(VIRTIO_GPU_DEVICE_ID_GENERATOR);
	if (id < 0)
		return id;

	char name[64];
	snprintf(name, sizeof(name), "graphics/virtio/%" B_PRId32, id);

	status = sDeviceManager->publish_device(info->node, name,
		VIRTIO_GPU_DEVICE_MODULE_NAME);
	if (status != B_OK)
		sDeviceManager->free_id(VIRTIO_GPU_DEVICE_ID_GENERATOR, id);
	return status;
}


//	#pragma mark -


module_dependency module_dependencies[] = {
	{B_DEVICE_MANAGER_MODULE_NAME, (module_info**)&sDeviceManager},
	{}
};

struct device_module_info sVirtioGpuDevice = {
	{
		VIRTIO_GPU_DEVICE_MODULE_NAME,
		0,
		NULL
	},

	virtio_gpu_init_device,
	virtio_gpu_uninit_device,
	NULL, // remove,

	virtio_gpu_open,
	virtio_gpu_close,
	virtio_gpu_free,
	virtio_gpu_read,
	virtio_gpu_write,
	NULL,	// io
	virtio_gpu_ioctl,

	NULL,	// select
	NULL,	// deselect
};

struct driver_module_info sVirtioGpuDriver = {
	{
		VIRTIO_GPU_DRIVER_MODULE_NAME,
		0,
		NULL
	},

	virtio_gpu_supports_device,
	virtio_gpu_register_device,
	virtio_gpu_init_driver,
	virtio_gpu_uninit_driver,
	virtio_gpu_register_child_devices,
	NULL,	// rescan
	NULL,	// removed
};

module_info* modules[] = {
	(module_info*)&sVirtioGpuDriver,
	(module_info*)&sVirtioGpuDevice,
	NULL
};

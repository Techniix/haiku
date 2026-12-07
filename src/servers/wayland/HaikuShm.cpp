#include "HaikuShm.h"

#include <stdio.h>
#include <string.h>

#include <map>

#include <OS.h>
#include <syscalls.h>
#include <vm_defs.h>

extern const struct wl_interface wl_shm_interface;


enum {
	SHM_VERSION = 1,
};


HaikuShmGlobal *HaikuShmGlobal::Create(struct wl_display *display)
{
	ObjectDeleter<HaikuShmGlobal> global(new(std::nothrow) HaikuShmGlobal());
	if (!global.IsSet()) return NULL;
	if (!global->Init(display, &wl_shm_interface, SHM_VERSION)) return NULL;
	return global.Detach();
}

void HaikuShmGlobal::Bind(struct wl_client *wl_client, uint32_t version, uint32_t id)
{
	HaikuShm *res = new(std::nothrow) HaikuShm();
	if (res == NULL) {
		wl_client_post_no_memory(wl_client);
		return;
	}
	if (!res->Init(wl_client, version, id)) {
		return;
	}
	res->SendFormat(WlShm::formatArgb8888);
	res->SendFormat(WlShm::formatXrgb8888);
}


/*!	Renga (#134 review): each pool keeps its descriptor open, so one client
	may hold at most kMaxPoolsPerClient pools; more is a protocol error for
	that client only (it is disconnected), not a full descriptor table for
	every client. Xwayland destroys its pools right after making a buffer;
	GTK and SDL keep a few. Counted per client on the Wayland looper.
	All clients together may hold at most kMaxPools (confirmation review
	of #134: four clients at the per-client cap would reach the
	compositor's 4096 descriptors, WaylandServer.cpp); the client whose
	pool would exceed it gets the error, the others keep theirs.
*/
static const int32 kMaxPoolsPerClient = 1024;
static const int32 kMaxPools = 3072;
static std::map<struct wl_client*, int32> sPoolsPerClient;
static int32 sPools = 0;


HaikuShmPool::~HaikuShmPool()
{
	if (fCountedClient == NULL)
		return;
	auto it = sPoolsPerClient.find(fCountedClient);
	if (it != sPoolsPerClient.end() && --it->second <= 0)
		sPoolsPerClient.erase(it);
	sPools--;
}


void HaikuShm::HandleCreatePool(uint32_t id, int32_t fd, int32_t size)
{
	FileDescriptorCloser fdCloser(fd);
	auto it = sPoolsPerClient.find(Client());
	if (it != sPoolsPerClient.end() && it->second >= kMaxPoolsPerClient) {
		wl_resource_post_error(ToResource(), HaikuShm::errorInvalidFd,
			"too many wl_shm pools (at most %" PRId32 " per client)",
			kMaxPoolsPerClient);
		return;
	}
	if (sPools >= kMaxPools) {
		wl_resource_post_error(ToResource(), HaikuShm::errorInvalidFd,
			"too many wl_shm pools (at most %" PRId32 " in all clients)",
			kMaxPools);
		return;
	}
	HaikuShmPool *pool = new(std::nothrow) HaikuShmPool();
	if (pool == NULL) {
		wl_client_post_no_memory(Client());
		return;
	}
	if (!pool->Init(Client(), Version(), id)) {
		return;
	}

	pool->fCountedClient = Client();
	sPoolsPerClient[Client()]++;
	sPools++;
	pool->fFd.SetTo(fdCloser.Detach());
	pool->Remap(size);
}


void HaikuShmPool::HandleCreateBuffer(uint32_t id, int32_t offset, int32_t width, int32_t height, int32_t stride, uint32_t format)
{
	HaikuShmBuffer *buffer = new(std::nothrow) HaikuShmBuffer();
	if (buffer == NULL) {
		wl_client_post_no_memory(Client());
		return;
	}
	if (!buffer->Init(Client(), Version(), id)) {
		return;
	}

	color_space colorSpace;
	switch (format) {
	case WlShm::formatArgb8888:
		colorSpace = B_RGBA32;
		break;
	case WlShm::formatXrgb8888:
		colorSpace = B_RGB32;
		break;
	default:
		wl_resource_post_error(ToResource(), HaikuShm::errorInvalidFormat, "unsupported format: %" PRIu32, format);
		return;
	}
	buffer->fAreaRef = fAreaRef;
	buffer->fBitmap.emplace(fAreaRef->Area(), offset, BRect(0, 0, width - 1, height - 1), 0, colorSpace, stride);
	if (buffer->fBitmap.value().InitCheck() < B_OK) {
		wl_resource_post_error(ToResource(), HaikuShm::errorInvalidFormat, "failed to create BBitmap: %s", strerror(buffer->fBitmap.value().InitCheck()));
		return;
	}
}

void HaikuShmPool::Remap(int32_t size)
{
#if 0
	fAddress = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fFd.Get(), 0);
	if (fAddress == MAP_FAILED) {
		fArea.SetTo(errno);
	} else {
		fArea.SetTo(area_for(fAddress));
		set_area_protection(fArea.Get(), B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA);
	}
#endif
	AreaDeleter area(_kern_map_file(
		"wl_shm",
		&fAddress,
		B_ANY_ADDRESS,
		size,
		B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA,
		REGION_NO_PRIVATE_MAP,
		true,
		fFd.Get(),
		0
	));
	if (!area.IsSet()) {
		wl_resource_post_error(ToResource(), HaikuShm::errorInvalidFd, "failed mmap fd %d: %s", fFd.Get(), strerror(area.Get()));
		return;
	}
	fAreaRef.SetTo(new(std::nothrow) HaikuShmAreaRef(area.Get()), true);
	if (!fAreaRef.IsSet()) {
		wl_client_post_no_memory(Client());
		return;
	}
	area.Detach();
	fSize = size;
}

void HaikuShmPool::HandleResize(int32_t size)
{
	Remap(size);
}

/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * Maps Renguin's vDSO (vdso/vdso.c, embedded as VDSO.h) into a Linux
 * process at exec and names it in the auxiliary vector (AT_SYSINFO_EHDR),
 * so glibc and musl read the clocks and the CPU number without a system
 * call.
 *
 * The image is one read-only, executable segment at address 0
 * (vdso/vdso-layout.ld), so it is copied as it is into a one-page area
 * named "[vdso]" (the name /proc/self/maps shows, which some programs
 * look for). Its data block (struct renguin_vdso_data, found by its magic)
 * gets the team's commpage address, where the vDSO finds Haiku's
 * real_time_data, and which time-stamp instructions the CPU has. fork()
 * copies the area with the rest of the address space; the commpage is at
 * the same address in the child.
 *
 * Switch: "vdso false" in the renguin driver settings (the Renguin
 * Manager's "Fast clocks (vDSO)") leaves it out; the C libraries then make
 * the system calls, as before.
 *
 * R13b PR 5: an i386 program gets the i386 vDSO instead (vdso/vdso32.c,
 * embedded as VDSO32.h, renguin_map_vdso32()): __kernel_vsyscall for
 * AT_SYSINFO and the clock functions, which make the system call (the
 * commpage lies above 4 GiB). The same switch leaves it out.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <string.h>

#include <arch_cpu.h>
#include <commpage.h>
#include <driver_settings.h>
#include <team.h>
#include <util/Random.h>
#include <vm/vm.h>

#include "VDSO.h"
#include "VDSO32.h"


#define VDSO_FEATURE_RDTSCP		0x1
#define VDSO_FEATURE_RDPID		0x2

// matches struct vdso_data in vdso/vdso.c
struct renguin_vdso_data {
	char	magic[16];
	uint64	commpage;
	uint32	features;
	uint32	reserved;
};

static const char kVdsoMagic[16] = { 'R', 'e', 'n', 'g', 'u', 'i', 'n', 'V',
	'd', 's', 'o', 'D', 'a', 't', 'a', '!' };

static int32 sVdsoDataOffset = -1;		// -2: not found, no vDSO

// R13b PR 5: the i386 vDSO goes at the first free range from here up, below
// the 32-bit stack's area (build_stack32(): RENGUIN_I386_TOP - 8 MiB, and
// since i386 ASLR up to 255 pages lower), and ends below it; i386 ASLR:
// from a random page offset in the MiB below that
static const addr_t kVdso32Top = RENGUIN_I386_TOP - 9 * 1024 * 1024;
static const addr_t kVdso32Base = kVdso32Top - 1024 * 1024;


//! Where the data block is in the image, once.
static int32
vdso_data_offset()
{
	if (sVdsoDataOffset != -1)
		return sVdsoDataOffset;
	int32 offset = -2;
	for (size_t i = 0; i + sizeof(renguin_vdso_data) <= kRenguinVdsoSize;
			i += 8) {
		if (memcmp(kRenguinVdso + i, kVdsoMagic, sizeof(kVdsoMagic)) == 0) {
			offset = (int32)i;
			break;
		}
	}
	if (offset < 0)
		dprintf("renguin: vDSO data block not found, vDSO left out\n");
	sVdsoDataOffset = offset;
	return offset;
}


static bool
vdso_enabled()
{
	bool enabled = true;
	if (void* handle = load_driver_settings("renguin")) {
		enabled = get_driver_boolean_parameter(handle, "vdso", true, true);
		unload_driver_settings(handle);
	}
	return enabled;
}


static uint32
vdso_features()
{
	uint32 features = 0;
	if (x86_check_feature(IA32_FEATURE_AMD_EXT_RDTSCP, FEATURE_EXT_AMD))
		features |= VDSO_FEATURE_RDTSCP;
	if (x86_check_feature(IA32_FEATURE_RDPID, FEATURE_7_ECX))
		features |= VDSO_FEATURE_RDPID;
	return features;
}


/*!	Maps the vDSO into \a team (the current team, during exec). Returns its
	address, or 0 when it is switched off or could not be mapped (the
	program then makes system calls, which always work).
*/
addr_t
renguin_map_vdso(Team* team)
{
	int32 dataOffset = vdso_data_offset();
	if (dataOffset < 0 || !vdso_enabled())
		return 0;

	// The kernel maps the commpage only for native programs, after the
	// personalities had their turn (team.cpp); exec has removed the old
	// one, and team->commpage_address still names it. Map it for the vDSO.
	area_id commPage = clone_commpage_area(team->id, &team->commpage_address);
	if (commPage < 0) {
		dprintf("renguin: commpage for the vDSO: %s\n", strerror(commPage));
		return 0;
	}

	size_t size = ROUNDUP(kRenguinVdsoSize, B_PAGE_SIZE);
	void* address = NULL;
	virtual_address_restrictions addressRestrictions = {};
	addressRestrictions.address_specification = B_RANDOMIZED_ANY_ADDRESS;
	physical_address_restrictions physicalRestrictions = {};
	// Made writable to fill it in, then read-only and executable: x86 has
	// one write permission for user and kernel, so Haiku refuses a
	// user-read-only area the kernel may write (arch_vm_supports_protection).
	area_id area = vm_create_anonymous_area(team->id, "[vdso]", size,
		B_FULL_LOCK, B_READ_AREA | B_WRITE_AREA | B_KERNEL_READ_AREA
			| B_KERNEL_WRITE_AREA,
		0, 0, &addressRestrictions, &physicalRestrictions, false, &address);
	if (area < 0) {
		dprintf("renguin: vDSO area: %s\n", strerror(area));
		return 0;
	}

	renguin_vdso_data vdsoData;
	memcpy(&vdsoData, kRenguinVdso + dataOffset, sizeof(vdsoData));
	vdsoData.commpage = (uint64)(addr_t)team->commpage_address;
	vdsoData.features = vdso_features();
	if (user_memcpy(address, kRenguinVdso, kRenguinVdsoSize) != B_OK
		|| user_memcpy((uint8*)address + dataOffset, &vdsoData,
			sizeof(vdsoData)) != B_OK) {
		vm_delete_area(team->id, area, true);
		return 0;
	}
	status_t status = vm_set_area_protection(area,
		B_READ_AREA | B_EXECUTE_AREA | B_KERNEL_READ_AREA, true);
	if (status != B_OK) {
		dprintf("renguin: vDSO protection: %s\n", strerror(status));
		vm_delete_area(team->id, area, true);
		return 0;
	}
	return (addr_t)address;
}


// #pragma mark - the i386 vDSO (R13b PR 5)


static int32 sVdso32Entry = -1;		// -2: no __kernel_vsyscall, no vDSO


/*!	The offset of \a name in the i386 vDSO image (vdso/vdso32.c, one
	PT_LOAD at address 0, so addresses are offsets), from its dynamic
	symbols; -1 if it has none of that name. The image is the module's own;
	every offset is still checked against its size.
*/
static int32
vdso32_symbol(const char* name)
{
	const uint8* image = kRenguinVdso32;
	const size_t size = kRenguinVdso32Size;
	auto word = [&](size_t offset, uint32* value) {
		if (offset > size || size - offset < 4)
			return false;
		memcpy(value, image + offset, 4);
		return true;
	};
	uint32 phoff, phnum;
	uint16 half;
	if (size < 52 || memcmp(image, "\177ELF", 4) != 0 || image[4] != 1
		|| !word(28, &phoff))
		return -1;
	memcpy(&half, image + 44, 2);
	phnum = half;
	uint32 dynamic = 0, dynamicSize = 0;
	for (uint32 i = 0; i < phnum; i++) {
		uint32 type, offset, fileSize;
		size_t entry = (size_t)phoff + i * 32;
		if (!word(entry, &type) || !word(entry + 4, &offset)
			|| !word(entry + 16, &fileSize))
			return -1;
		if (type == RENGUIN_PT_DYNAMIC) {
			dynamic = offset;
			dynamicSize = fileSize;
		}
	}
	uint32 symbols = 0, strings = 0, hash = 0;
	for (uint32 offset = 0; offset + 8 <= dynamicSize; offset += 8) {
		uint32 tag, value;
		if (!word(dynamic + offset, &tag) || !word(dynamic + offset + 4, &value))
			return -1;
		if (tag == 0)
			break;
		if (tag == 6)			// DT_SYMTAB
			symbols = value;
		else if (tag == 5)		// DT_STRTAB
			strings = value;
		else if (tag == 4)		// DT_HASH
			hash = value;
	}
	uint32 count;
	if (symbols == 0 || strings == 0 || hash == 0 || !word(hash + 4, &count))
		return -1;
	const size_t nameLength = strlen(name) + 1;
	for (uint32 i = 1; i < count; i++) {
		uint32 nameOffset, value;
		size_t entry = (size_t)symbols + i * 16;
		if (!word(entry, &nameOffset) || !word(entry + 4, &value))
			return -1;
		size_t at = (size_t)strings + nameOffset;
		if (at < size && size - at >= nameLength
			&& memcmp(image + at, name, nameLength) == 0) {
			return value < size ? (int32)value : -1;
		}
	}
	return -1;
}


/*!	Maps the i386 vDSO into \a team (the current team, during the exec of
	an i386 program) below 4 GiB, under the 32-bit stack's area
	(build_stack32()). Returns its address and in \a _entry that of
	__kernel_vsyscall (AT_SYSINFO), or 0 when it is switched off ("vdso
	false", as the x86-64 one) or could not be mapped: the C libraries then
	make their int $0x80 calls themselves.
*/
addr_t
renguin_map_vdso32(Team* team, addr_t* _entry)
{
	*_entry = 0;
	if (sVdso32Entry == -1) {
		int32 entry = vdso32_symbol("__kernel_vsyscall");
		if (entry < 0)
			dprintf("renguin: i386 vDSO without __kernel_vsyscall, left out\n");
		sVdso32Entry = entry < 0 ? -2 : entry;
	}
	if (sVdso32Entry < 0 || !vdso_enabled())
		return 0;

	size_t size = ROUNDUP(kRenguinVdso32Size, B_PAGE_SIZE);
	void* address = (void*)(kVdso32Base
		+ (addr_t)(secure_random_value() % RENGUIN_I386_RANDOM_PAGES)
			* B_PAGE_SIZE);
	virtual_address_restrictions addressRestrictions = {};
	addressRestrictions.address = address;
	addressRestrictions.address_specification = B_BASE_ADDRESS;
	physical_address_restrictions physicalRestrictions = {};
	area_id area = vm_create_anonymous_area(team->id, "[vdso]", size,
		B_FULL_LOCK, B_READ_AREA | B_WRITE_AREA | B_KERNEL_READ_AREA
			| B_KERNEL_WRITE_AREA,
		0, 0, &addressRestrictions, &physicalRestrictions, false, &address);
	if (area < 0) {
		dprintf("renguin: i386 vDSO area: %s\n", strerror(area));
		return 0;
	}
	status_t status = B_OK;
	if ((addr_t)address + size > kVdso32Top)
		status = B_NO_MEMORY;
	else if (user_memcpy(address, kRenguinVdso32, kRenguinVdso32Size) != B_OK)
		status = B_BAD_ADDRESS;
	else {
		status = vm_set_area_protection(area,
			B_READ_AREA | B_EXECUTE_AREA | B_KERNEL_READ_AREA, true);
	}
	if (status != B_OK) {
		dprintf("renguin: i386 vDSO: %s\n", strerror(status));
		vm_delete_area(team->id, area, true);
		return 0;
	}
	*_entry = (addr_t)address + sVdso32Entry;
	return (addr_t)address;
}


/*!	The address of the i386 vDSO's __kernel_rt_sigreturn (\a rt) or
	__kernel_sigreturn in the team whose data is \a data, or 0 when it has
	no i386 vDSO: the return address of a signal handler set without
	SA_RESTORER (signal.cpp).
*/
addr_t
renguin_vdso32_sigreturn(const renguin_team* data, bool rt)
{
	static int32 sOffsets[2] = { -1, -1 };
	if (data == NULL || !data->ia32 || data->vdso_base == 0)
		return 0;
	int32& offset = sOffsets[rt ? 1 : 0];
	if (offset == -1) {
		int32 found = vdso32_symbol(rt ? "__kernel_rt_sigreturn"
			: "__kernel_sigreturn");
		offset = found < 0 ? -2 : found;
	}
	return offset < 0 ? 0 : data->vdso_base + offset;
}

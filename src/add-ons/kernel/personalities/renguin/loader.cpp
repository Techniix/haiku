/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * Linux x86-64 executable loader and process entry.
 *
 * This plays the role of FreeBSD's imgact_elf.c with the Linux brand
 * (__elfN(imgact), __elfN(load_file), linux_exec_setregs()): it maps the
 * executable and, for dynamic programs, the Linux ELF interpreter (ld-linux or
 * ld-musl) from the Linux root, builds the Linux initial stack (argc, argv,
 * envp, auxv) and enters userland with Linux register state. Haiku's
 * runtime_loader is never mapped into a Linux team.
 *
 * Mapping mirrors Haiku's elf_load_user_image() (src/system/kernel/elf.cpp):
 * file-backed vm_map_file() areas for each PT_LOAD, zeroing of the partial
 * last page, an anonymous area for the rest of .bss, then the real
 * protection. Unlike Haiku's loader it does no relocation: ET_EXEC images go
 * at their link addresses and ET_DYN images (static-pie executables, the
 * interpreter) at a randomly chosen base; ld.so relocates itself.
 */


#include "renguin.h"

#include <string.h>

#include <KernelExport.h>
#include <OS.h>

#include <AutoDeleter.h>

#include <arch/x86/arch_thread.h>
#include <arch/x86/64/descriptors.h>
#include <arch/x86/64/ia32_segments.h>
#include <arch/x86/arch_cpu.h>
#include <arch/x86/64/iframe.h>
#include <cpu.h>
#include <image_defs.h>
#include <kernel.h>
#include <kimage.h>
#include <team.h>
#include <thread.h>
#include <user_thread_defs.h>
#include <util/Random.h>
#include <util/AutoLock.h>
#include <util/ThreadAutoLock.h>
#include <vfs.h>
#include <vm/vm.h>
#include <vm/vm_types.h>

#include <syscalls.h>
#include <vm_defs.h>

#include <fcntl.h>
#include <sys/stat.h>


//#define TRACE_RENGUIN_LOADER
#ifdef TRACE_RENGUIN_LOADER
#	define TRACE(x...) dprintf("renguin loader: " x)
#else
#	define TRACE(x...) ;
#endif
#define ERROR(x...) dprintf("renguin loader: " x)


static const uint64 kLinuxPageSize = 4096;
static const uint16 kMaxProgramHeaders = 128;
static const size_t kMaxInterpreterPath = 256;


// Interpreters that mark a program as Linux. Matched by prefix, so versioned
// names and the multiarch locations are covered.
static const char* const kLinuxInterpreterPrefixes[] = {
	"/lib64/ld-linux-x86-64.so",
	"/lib/ld-linux-x86-64.so",
	"/lib/x86_64-linux-gnu/ld-linux-x86-64.so",
	"/usr/lib64/ld-linux-x86-64.so",
	"/lib/ld-musl-x86_64.so",
	"/lib64/ld-linux.so",		// FreeBSD's "short" glibc form
};

// R13b PR 5: the interpreters of i386 programs (glibc's, Debian's multiarch
// location, musl's)
static const char* const kLinuxI386InterpreterPrefixes[] = {
	"/lib/ld-linux.so.2",
	"/lib/i386-linux-gnu/ld-linux.so.2",
	"/usr/lib/ld-linux.so.2",
	"/usr/lib/i386-linux-gnu/ld-linux.so.2",
	"/lib/ld-musl-i386.so.1",
};

// R13b PR 5: where an i386 ET_DYN image goes when nothing is there (the
// next free range at or above it): a PIE program where Linux's compat
// tasks have it, its interpreter at the start of the i386 mmap() range
// (mem.cpp); below RENGUIN_I386_TOP either way (checked after mapping).
// i386 ASLR: each plus a random page offset (i386_random_offset()), and
// the stack's top minus one
static const addr_t kI386ProgramBase = 0x56555000;
static const addr_t kI386MmapBase = 0x40000000;
// R16 PR 4: an i386 team's mmap() grows down from 128 MiB below its top,
// as Linux's mmap_base() puts it for a compat task (the stack's gap of at
// least 128 MiB; the stack and the vDSO are above it), and so does its
// interpreter; kI386MmapBase is only the bottom-up fallback (mem.cpp).
// Wine's preloader and ntdll need the ranges below 0x82000000.
static const addr_t kI386MmapTop = RENGUIN_I386_TOP - 128 * 1024 * 1024;


/*!	i386 ASLR (batch 18): a random offset of 0 to 255 pages, from the
	kernel's secure random, for one base of an i386 team: 8 bits, as
	Linux's compat tasks get (mmap_rnd_compat_bits' default).
*/
static addr_t
i386_random_offset()
{
	return (addr_t)(secure_random_value() % RENGUIN_I386_RANDOM_PAGES)
		* B_PAGE_SIZE;
}


struct linux_image_info {
	bool	is32;			// R13b: an i386 image (ELFCLASS32, EM_386)
	addr_t	bias;			// load bias (0 for ET_EXEC)
	addr_t	entry;			// biased entry point
	addr_t	phdr;			// biased address of the program headers, or 0
	uint16	phentsize;
	uint16	phnum;
	addr_t	low;			// lowest mapped address
	addr_t	high;			// end of the highest segment (p_vaddr + p_memsz)
	char	interpreter[kMaxInterpreterPath];	// PT_INTERP, or ""
};


static status_t
read_exactly(int fd, off_t pos, void* buffer, size_t size)
{
	ssize_t read = _kern_read(fd, pos, buffer, size);
	if (read < 0)
		return read;
	if ((size_t)read != size)
		return B_BAD_DATA;
	return B_OK;
}


static bool
is_linux_interpreter(const char* path)
{
	for (size_t i = 0; i < B_COUNT_OF(kLinuxInterpreterPrefixes); i++) {
		const char* prefix = kLinuxInterpreterPrefixes[i];
		if (strncmp(path, prefix, strlen(prefix)) == 0)
			return true;
	}
	return false;
}


static bool
is_linux_i386_interpreter(const char* path)
{
	for (size_t i = 0; i < B_COUNT_OF(kLinuxI386InterpreterPrefixes); i++) {
		const char* prefix = kLinuxI386InterpreterPrefixes[i];
		if (strncmp(path, prefix, strlen(prefix)) == 0)
			return true;
	}
	return false;
}


static bool
is_valid_x86_64_elf(const renguin_ehdr* ehdr)
{
	return memcmp(ehdr->e_ident, "\177ELF", 4) == 0
		&& ehdr->e_ident[RENGUIN_EI_CLASS] == RENGUIN_ELFCLASS64
		&& ehdr->e_ident[RENGUIN_EI_DATA] == RENGUIN_ELFDATA2LSB
		&& ehdr->e_machine == RENGUIN_EM_X86_64
		&& (ehdr->e_type == RENGUIN_ET_EXEC || ehdr->e_type == RENGUIN_ET_DYN);
}


/*!	R13b: an i386 image: ELFCLASS32, little-endian, EM_386, ET_EXEC
	(at its link address) or, since PR 5, ET_DYN (a PIE program, a
	static-pie one or the interpreter ld-linux.so.2, at a base the loader
	chooses below 4 GiB).
	\a raw is the file's first bytes (at least 52, Elf32_Ehdr).
*/
static bool
is_valid_i386_elf(const uint8* raw, size_t size)
{
	if (size < 52 || memcmp(raw, "\177ELF", 4) != 0
		|| raw[RENGUIN_EI_CLASS] != RENGUIN_ELFCLASS32
		|| raw[RENGUIN_EI_DATA] != RENGUIN_ELFDATA2LSB) {
		return false;
	}
	uint16 type, machine;
	memcpy(&type, raw + 16, 2);
	memcpy(&machine, raw + 18, 2);
	return machine == RENGUIN_EM_386
		&& (type == RENGUIN_ET_EXEC || type == RENGUIN_ET_DYN);
}


/*!	R13b: Elf32_Ehdr (52 bytes) into the loader's 64-bit form. Its
	e_phentsize says what read_program_headers() hands back (the converted
	entries); the file's own entry size is checked there.
*/
static void
convert_ehdr32(const uint8* raw, renguin_ehdr* ehdr)
{
	memset(ehdr, 0, sizeof(*ehdr));
	memcpy(ehdr->e_ident, raw, 16);
	uint32 word;
	uint16 half;
	memcpy(&half, raw + 16, 2); ehdr->e_type = half;
	memcpy(&half, raw + 18, 2); ehdr->e_machine = half;
	memcpy(&word, raw + 20, 4); ehdr->e_version = word;
	memcpy(&word, raw + 24, 4); ehdr->e_entry = word;
	memcpy(&word, raw + 28, 4); ehdr->e_phoff = word;
	memcpy(&word, raw + 32, 4); ehdr->e_shoff = word;
	memcpy(&word, raw + 36, 4); ehdr->e_flags = word;
	memcpy(&half, raw + 40, 2); ehdr->e_ehsize = half;
	memcpy(&half, raw + 42, 2); ehdr->e_phentsize = half;
	memcpy(&half, raw + 44, 2); ehdr->e_phnum = half;
	memcpy(&half, raw + 46, 2); ehdr->e_shentsize = half;
	memcpy(&half, raw + 48, 2); ehdr->e_shnum = half;
	memcpy(&half, raw + 50, 2); ehdr->e_shstrndx = half;
}


/*!	R13b: reads an i386 image's program headers (Elf32_Phdr, 32 bytes
	each, as the file says) and hands them back in the loader's 64-bit
	form; \a ehdr's e_phentsize becomes the converted entries' size.
*/
static status_t
read_program_headers32(int fd, renguin_ehdr* ehdr, renguin_phdr** _phdrs)
{
	if (ehdr->e_phnum == 0 || ehdr->e_phnum > kMaxProgramHeaders
		|| ehdr->e_phentsize != 32) {
		return B_NOT_AN_EXECUTABLE;
	}
	size_t fileSize = (size_t)ehdr->e_phnum * 32;
	uint8* raw = (uint8*)malloc(fileSize);
	renguin_phdr* phdrs = (renguin_phdr*)calloc(ehdr->e_phnum,
		sizeof(renguin_phdr));
	if (raw == NULL || phdrs == NULL) {
		free(raw);
		free(phdrs);
		return B_NO_MEMORY;
	}
	MemoryDeleter rawDeleter(raw);
	status_t status = read_exactly(fd, ehdr->e_phoff, raw, fileSize);
	if (status != B_OK) {
		free(phdrs);
		return status;
	}
	for (int i = 0; i < ehdr->e_phnum; i++) {
		const uint8* entry = raw + (size_t)i * 32;
		uint32 field[8];
		memcpy(field, entry, sizeof(field));
		// p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags,
		// p_align
		phdrs[i].p_type = field[0];
		phdrs[i].p_offset = field[1];
		phdrs[i].p_vaddr = field[2];
		phdrs[i].p_paddr = field[3];
		phdrs[i].p_filesz = field[4];
		phdrs[i].p_memsz = field[5];
		phdrs[i].p_flags = field[6];
		phdrs[i].p_align = field[7];
	}
	ehdr->e_phentsize = sizeof(renguin_phdr);
	*_phdrs = phdrs;
	return B_OK;
}


static status_t
read_program_headers(int fd, const renguin_ehdr* ehdr, renguin_phdr** _phdrs)
{
	if (ehdr->e_phnum == 0 || ehdr->e_phnum > kMaxProgramHeaders
		|| ehdr->e_phentsize < sizeof(renguin_phdr)) {
		return B_NOT_AN_EXECUTABLE;
	}

	size_t size = (size_t)ehdr->e_phnum * ehdr->e_phentsize;
	renguin_phdr* phdrs = (renguin_phdr*)malloc(size);
	if (phdrs == NULL)
		return B_NO_MEMORY;

	status_t status = read_exactly(fd, ehdr->e_phoff, phdrs, size);
	if (status != B_OK) {
		free(phdrs);
		return status;
	}

	*_phdrs = phdrs;
	return B_OK;
}


static inline const renguin_phdr*
program_header(const renguin_phdr* phdrs, const renguin_ehdr* ehdr, int index)
{
	return (const renguin_phdr*)((const uint8*)phdrs
		+ (size_t)index * ehdr->e_phentsize);
}


/*!	Looks for an NT_GNU_ABI_TAG note whose OS field is Linux. glibc's crt
	files add one to every program (abi-note.S), including static ones; this is
	how FreeBSD's linux_trans_osrel()/brand note matching recognizes them.
*/
static bool
has_linux_abi_note(int fd, const renguin_phdr* phdr)
{
	if (phdr->p_filesz < 32 || phdr->p_filesz > 4096)
		return false;

	uint8* notes = (uint8*)malloc(phdr->p_filesz);
	if (notes == NULL)
		return false;
	MemoryDeleter notesDeleter(notes);
	if (read_exactly(fd, phdr->p_offset, notes, phdr->p_filesz) != B_OK)
		return false;

	size_t offset = 0;
	while (offset + 12 <= phdr->p_filesz) {
		uint32 nameSize, descSize, type;
		memcpy(&nameSize, notes + offset, 4);
		memcpy(&descSize, notes + offset + 4, 4);
		memcpy(&type, notes + offset + 8, 4);
		size_t nameOffset = offset + 12;
		size_t descOffset = nameOffset + ((nameSize + 3) & ~3u);
		size_t next = descOffset + ((descSize + 3) & ~3u);
		if (next > phdr->p_filesz || next <= offset)
			break;

		if (type == RENGUIN_NT_GNU_ABI_TAG && nameSize == 4
			&& memcmp(notes + nameOffset, "GNU", 4) == 0 && descSize >= 16) {
			uint32 os;
			memcpy(&os, notes + descOffset, 4);
			return os == RENGUIN_GNU_ABI_LINUX;
		}
		offset = next;
	}
	return false;
}


/*!	True if the executable has a PT_INTERP, or a PT_DYNAMIC with a
	DT_NEEDED entry (or one that cannot be read): it needs a loader and
	shared libraries, which a branded static Linux program never does.
*/
static bool
needs_shared_libraries(int fd, const renguin_ehdr* ehdr,
	const renguin_phdr* phdrs)
{
	static const size_t kMaxDynamicSize = 64 * 1024;
	for (int i = 0; i < ehdr->e_phnum; i++) {
		const renguin_phdr* phdr = program_header(phdrs, ehdr, i);
		if (phdr->p_type == RENGUIN_PT_INTERP)
			return true;
		if (phdr->p_type != RENGUIN_PT_DYNAMIC)
			continue;
		if (phdr->p_filesz == 0)
			continue;
		if (phdr->p_filesz > kMaxDynamicSize)
			return true;
		uint64* dynamic = (uint64*)malloc(phdr->p_filesz);
		if (dynamic == NULL)
			return true;
		MemoryDeleter dynamicDeleter(dynamic);
		if (read_exactly(fd, phdr->p_offset, dynamic, phdr->p_filesz)
				!= B_OK) {
			return true;
		}
		// Elf64_Dyn: d_tag, d_val; DT_NULL (0) ends, DT_NEEDED is 1
		size_t count = phdr->p_filesz / (2 * sizeof(uint64));
		for (size_t entry = 0; entry < count; entry++) {
			uint64 tag = dynamic[entry * 2];
			if (tag == 0)
				break;
			if (tag == 1)
				return true;
		}
	}
	return false;
}


/*!	Decides whether an executable is a Linux program. The order follows
	FreeBSD's __elfN(get_brandinfo)(): the interpreter path, then the OS/ABI
	byte, then the ABI note.

	Haiku's own executables carry no GNU ABI note and Haiku's runtime_loader
	as interpreter (or none); EI_OSABI is 0, or 3 (GNU) when lld or GCC
	used GNU extensions such as IFUNCs, which counts only for programs
	without shared libraries. So they are never claimed. A static musl or
	Go program has none of the markers either; it is claimed by rule 4
	when it is fully static (A-17), and renguin-brand (like FreeBSD's
	brandelf) marks the others.
*/
/*!	R13b: an i386 program is claimed when its interpreter is a known i386
	Linux one (PR 5: ld-linux.so.2, ld-musl-i386), or, without an
	interpreter (static, or static-pie with PT_DYNAMIC for its own
	relocations), when it says it is Linux (OSABI Linux, or a GNU ABI note
	saying Linux) or is unmarked and fully static (rule 4 below). Haiku has
	no 32-bit programs of its own on x86-64, so nothing native is taken; an
	unknown interpreter is not.
*/
static status_t
probe_i386_executable(const foreign_exec_args* args)
{
	renguin_ehdr ehdr;
	convert_ehdr32(args->header, &ehdr);
	if (ehdr.e_entry == 0)
		return B_NOT_SUPPORTED;
	renguin_phdr* phdrs;
	if (read_program_headers32(args->fd, &ehdr, &phdrs) != B_OK)
		return B_NOT_SUPPORTED;
	MemoryDeleter phdrsDeleter(phdrs);
	bool linuxNote = false;
	bool dynamic = false;
	for (int i = 0; i < ehdr.e_phnum; i++) {
		const renguin_phdr* phdr = &phdrs[i];
		if (phdr->p_type == RENGUIN_PT_INTERP) {
			char interpreter[kMaxInterpreterPath];
			if (phdr->p_filesz == 0 || phdr->p_filesz >= sizeof(interpreter)
				|| read_exactly(args->fd, phdr->p_offset, interpreter,
					phdr->p_filesz) != B_OK) {
				return B_NOT_SUPPORTED;
			}
			interpreter[phdr->p_filesz] = '\0';
			return is_linux_i386_interpreter(interpreter) ? B_OK
				: B_NOT_SUPPORTED;
		}
		if (phdr->p_type == RENGUIN_PT_DYNAMIC)
			dynamic = true;
		if (phdr->p_type == RENGUIN_PT_NOTE
			&& has_linux_abi_note(args->fd, phdr)) {
			linuxNote = true;
		}
	}
	if (linuxNote || ehdr.e_ident[RENGUIN_EI_OSABI] == RENGUIN_ELFOSABI_LINUX)
		return B_OK;
	if (!dynamic && ehdr.e_type == RENGUIN_ET_EXEC
		&& ehdr.e_ident[RENGUIN_EI_OSABI] == RENGUIN_ELFOSABI_SYSV) {
		return B_OK;
	}
	return B_NOT_SUPPORTED;
}


static status_t
probe_executable(const foreign_exec_args* args)
{
	if (args->header_size < sizeof(renguin_ehdr))
		return B_NOT_SUPPORTED;

	const renguin_ehdr* ehdr = (const renguin_ehdr*)args->header;
	if (is_valid_i386_elf(args->header, args->header_size))
		return probe_i386_executable(args);
	if (!is_valid_x86_64_elf(ehdr) || ehdr->e_entry == 0)
		return B_NOT_SUPPORTED;

	renguin_phdr* phdrs;
	if (read_program_headers(args->fd, ehdr, &phdrs) != B_OK)
		return B_NOT_SUPPORTED;
	MemoryDeleter phdrsDeleter(phdrs);

	// 1. A known Linux interpreter. Any other interpreter (Haiku's
	// runtime_loader, or an unusual Linux one such as Nix's) falls through to
	// the other checks.
	for (int i = 0; i < ehdr->e_phnum; i++) {
		const renguin_phdr* phdr = program_header(phdrs, ehdr, i);
		if (phdr->p_type != RENGUIN_PT_INTERP)
			continue;
		char interpreter[kMaxInterpreterPath];
		if (phdr->p_filesz == 0 || phdr->p_filesz >= sizeof(interpreter)
			|| read_exactly(args->fd, phdr->p_offset, interpreter,
				phdr->p_filesz) != B_OK) {
			return B_NOT_SUPPORTED;
		}
		interpreter[phdr->p_filesz] = '\0';
		if (is_linux_interpreter(interpreter))
			return B_OK;
		break;
	}

	// 2. Branded Linux/GNU (glibc's static programs with IFUNCs, or
	// renguin-brand), but only for programs that need no shared library:
	// no PT_INTERP and no DT_NEEDED (static, or static-pie with only
	// PT_DYNAMIC for its own relocations). The brand alone proves nothing
	// for a dynamically linked program: lld and GCC brand native Haiku
	// programs GNU too when they use IFUNCs or other GNU extensions, and
	// those have PT_DYNAMIC with DT_NEEDED libroot.so and no PT_INTERP (Haiku
	// links executables with -shared). A dynamic Linux program has a Linux
	// interpreter and was taken by check 1 (Chromium R-8: V8's mksnapshot
	// died with SIGSEGV as a "Linux" program, 2026-11-15).
	if (ehdr->e_ident[RENGUIN_EI_OSABI] == RENGUIN_ELFOSABI_LINUX
		&& !needs_shared_libraries(args->fd, ehdr, phdrs))
		return B_OK;

	// 3. A GNU ABI note saying Linux.
	bool isDynamic = false;
	for (int i = 0; i < ehdr->e_phnum; i++) {
		const renguin_phdr* phdr = program_header(phdrs, ehdr, i);
		if (phdr->p_type == RENGUIN_PT_NOTE && has_linux_abi_note(args->fd, phdr))
			return B_OK;
		if (phdr->p_type == RENGUIN_PT_INTERP
			|| phdr->p_type == RENGUIN_PT_DYNAMIC) {
			isDynamic = true;
		}
	}

	// 4. Fallback brand, like FreeBSD's kern.elf64.fallback_brand, but
	// scoped: a fully static, unmarked ET_EXEC program (no PT_INTERP, no
	// PT_DYNAMIC) is taken to be Linux; static musl and Go programs carry
	// no marker. Haiku's own programs never match: Haiku links executables
	// with -shared (buildtools gcc/config/i386/haiku64.h LINK_SPEC), so
	// they have no PT_INTERP, but they always have PT_DYNAMIC (every one
	// needs libroot.so). Until A-17 (maintainer, 2026-12-14) this applied
	// only when a Linux program executed it, so the same static program
	// started from Terminal or Tracker ran as a Haiku program and crashed
	// in its C library's start-up (R19's unbranded LTP programs).
	if (!isDynamic && ehdr->e_type == RENGUIN_ET_EXEC
		&& ehdr->e_ident[RENGUIN_EI_OSABI] == RENGUIN_ELFOSABI_SYSV) {
		return B_OK;
	}

	return B_NOT_SUPPORTED;
}


/*!	Batch 14: a claimed program is loaded next, so its team's pending
	chroot() root must survive the release that comes before the load
	(path.cpp, renguin_exec_claim()). That is the only state the
	probe changes, and only Renguin's own.

	batch 17 (R1a, security model section 6.2): the exec of a thread with
	a seccomp mode or no_new_privs claims every image, so that a native one
	is never started by the kernel's native loader; renguin_load() refuses
	it. This is the decision on the image the kernel maps, on its open
	file, after the whole "#!" chain (execve() resolved that).
*/
status_t
renguin_probe(const foreign_exec_args* args)
{
	// R1c: the team's own exec (its other threads are gone) records the
	// exec'ing thread's confinement as it is now, which a TSYNC from
	// another thread may have changed since execve() (path.cpp).
	Thread* current = thread_get_current_thread();
	if (args->team != NULL && args->team == current->team
		&& args->team->personality_data != NULL) {
		renguin_confinement confinement;
		renguin_current_confinement_copy(&confinement);
		status_t refreshed = renguin_exec_refresh(args->team->id,
			&confinement);
		renguin_confinement_put(&confinement);
		if (refreshed != B_OK)
			return refreshed;
	}

	status_t status = probe_executable(args);
	if (args->team != NULL
		&& renguin_exec_claim(args->team->id, status == B_OK)) {
		return B_OK;
	}
	return status;
}


bool
renguin_is_linux_image(int fd, const uint8* header, size_t headerSize,
	Team* team)
{
	foreign_exec_args args = {};
	args.team = team;
	args.fd = fd;
	args.header = header;
	args.header_size = headerSize;
	return probe_executable(&args) == B_OK;
}


static uint32
segment_protection(uint32 flags)
{
	uint32 protection = 0;
	if ((flags & RENGUIN_PF_R) != 0)
		protection |= B_READ_AREA;
	if ((flags & RENGUIN_PF_W) != 0)
		protection |= B_WRITE_AREA;
	if ((flags & RENGUIN_PF_X) != 0)
		protection |= B_EXECUTE_AREA;
	return protection;
}


/*!	Maps one PT_LOAD segment at \a bias + p_vaddr: the file-backed part, the
	zeroed tail of its last page, and an anonymous area for the remaining
	.bss. Every area gets the segment's protection at the end.
*/
static status_t
map_segment(team_id teamID, int fd, const renguin_phdr* phdr, addr_t bias,
	const char* baseName, int index)
{
	char name[B_OS_NAME_LENGTH];
	addr_t vaddr = phdr->p_vaddr + bias;
	addr_t pageOffset = vaddr % B_PAGE_SIZE;
	addr_t pageStart = vaddr - pageOffset;

	if (phdr->p_memsz < phdr->p_filesz
		|| (phdr->p_offset % B_PAGE_SIZE) != pageOffset) {
		ERROR("segment %d is misaligned\n", index);
		return B_NOT_AN_EXECUTABLE;
	}

	size_t fileUpperBound = 0;
	if (phdr->p_filesz > 0)
		fileUpperBound = ROUNDUP(pageOffset + phdr->p_filesz, B_PAGE_SIZE);
	size_t memUpperBound = ROUNDUP(pageOffset + phdr->p_memsz, B_PAGE_SIZE);

	const uint32 loadProtection = B_KERNEL_READ_AREA | B_KERNEL_WRITE_AREA;
	area_id fileArea = -1;
	area_id bssArea = -1;

	if (fileUpperBound > 0) {
		snprintf(name, sizeof(name), "%s_seg%d", baseName, index);
		void* address = (void*)pageStart;
		fileArea = vm_map_file(teamID, name, &address, B_EXACT_ADDRESS,
			fileUpperBound, loadProtection, REGION_PRIVATE_MAP, false, fd,
			phdr->p_offset - pageOffset);
		if (fileArea < 0) {
			ERROR("mapping segment %d at %#" B_PRIxADDR " failed: %s\n", index,
				pageStart, strerror(fileArea));
			return fileArea;
		}

		// Zero the part of the last file page past p_filesz (partial .bss).
		if (phdr->p_memsz > phdr->p_filesz) {
			addr_t zeroStart = vaddr + phdr->p_filesz;
			addr_t zeroEnd = ROUNDUP(zeroStart, B_PAGE_SIZE);
			if (zeroEnd > zeroStart
				&& user_memset((void*)zeroStart, 0, zeroEnd - zeroStart)
					!= B_OK) {
				return B_BAD_ADDRESS;
			}
		}
	}

	if (memUpperBound > fileUpperBound) {
		snprintf(name, sizeof(name), "%s_bss%d", baseName, index);
		virtual_address_restrictions virtualRestrictions = {};
		virtualRestrictions.address = (void*)(pageStart + fileUpperBound);
		virtualRestrictions.address_specification = B_EXACT_ADDRESS;
		physical_address_restrictions physicalRestrictions = {};
		void* address;
		bssArea = create_area_etc(teamID, name, memUpperBound - fileUpperBound,
			B_NO_LOCK, loadProtection, 0, 0, &virtualRestrictions,
			&physicalRestrictions, &address);
		if (bssArea < 0) {
			ERROR("allocating bss %d failed: %s\n", index, strerror(bssArea));
			return bssArea;
		}
	}

	uint32 protection = segment_protection(phdr->p_flags);
	if (fileArea >= 0) {
		status_t status = vm_set_area_protection(fileArea, protection, true);
		if (status != B_OK)
			return status;
	}
	if (bssArea >= 0) {
		status_t status = vm_set_area_protection(bssArea, protection, true);
		if (status != B_OK)
			return status;
	}
	return B_OK;
}


/*!	Maps the ELF image open as kernel FD \a fd into \a team. Fills in \a info.
	\a isInterpreter selects the area names and forbids a nested PT_INTERP;
	an interpreter must be of the program's class (\a want32, R13b PR 5:
	ld-linux.so.2 for an i386 program, never the x86-64 one, and the other
	way round). An i386 ET_DYN image goes at the first free range from
	\a i386Base up; R16 PR 4: an i386 interpreter at the highest free range
	below \a i386Base (top-down, as Linux maps it), and only where there
	is none, at the first free range from \a i386Fallback up (the team's
	randomized mmap32_base, so the fallback keeps ASLR).
*/
static status_t
load_elf_image(Team* team, int fd, bool isInterpreter, bool want32,
	addr_t i386Base, addr_t i386Fallback, linux_image_info* info)
{
	memset(info, 0, sizeof(*info));

	renguin_ehdr ehdr;
	status_t status = read_exactly(fd, 0, &ehdr, sizeof(ehdr));
	if (status != B_OK)
		return status;
	// R13b: an i386 image; PR 5: also a dynamic one and an interpreter
	const bool is32 = is_valid_i386_elf((const uint8*)&ehdr, sizeof(ehdr));
	if (isInterpreter && is32 != want32) {
		ERROR("the interpreter is not a%s image\n",
			want32 ? "n i386" : "n x86-64");
		return B_NOT_AN_EXECUTABLE;
	}
	// the file's own program header entry size (AT_PHENT, the PT_LOAD
	// that holds the table)
	uint16 fileEntrySize;
	renguin_phdr* phdrs;
	if (is32) {
		uint8 raw[52];
		memcpy(raw, &ehdr, sizeof(raw));
		convert_ehdr32(raw, &ehdr);
		fileEntrySize = ehdr.e_phentsize;
		status = read_program_headers32(fd, &ehdr, &phdrs);
	} else {
		if (!is_valid_x86_64_elf(&ehdr)) {
			ERROR("not an x86-64 ELF image\n");
			return B_NOT_AN_EXECUTABLE;
		}
		fileEntrySize = ehdr.e_phentsize;
		status = read_program_headers(fd, &ehdr, &phdrs);
	}
	if (status != B_OK)
		return status;
	MemoryDeleter phdrsDeleter(phdrs);

	// Find the address span of the PT_LOAD segments.
	addr_t low = ~(addr_t)0;
	addr_t high = 0;
	for (int i = 0; i < ehdr.e_phnum; i++) {
		const renguin_phdr* phdr = program_header(phdrs, &ehdr, i);
		if (phdr->p_type == RENGUIN_PT_LOAD) {
			addr_t start = ROUNDDOWN(phdr->p_vaddr, B_PAGE_SIZE);
			addr_t end = phdr->p_vaddr + phdr->p_memsz;
			if (end < phdr->p_vaddr) {
				ERROR("segment %d wraps around\n", i);
				return B_NOT_AN_EXECUTABLE;
			}
			if (start < low)
				low = start;
			if (end > high)
				high = end;
		} else if (phdr->p_type == RENGUIN_PT_INTERP) {
			if (isInterpreter) {
				ERROR("interpreter has an interpreter\n");
				return B_NOT_AN_EXECUTABLE;
			}
			if (phdr->p_filesz == 0
				|| phdr->p_filesz >= sizeof(info->interpreter)) {
				return B_NOT_AN_EXECUTABLE;
			}
			status = read_exactly(fd, phdr->p_offset, info->interpreter,
				phdr->p_filesz);
			if (status != B_OK)
				return status;
			info->interpreter[phdr->p_filesz] = '\0';
		}
	}
	if (high == 0) {
		ERROR("no loadable segments\n");
		return B_NOT_AN_EXECUTABLE;
	}
	high = ROUNDUP(high, B_PAGE_SIZE);

	// ET_EXEC goes at its link address. ET_DYN goes wherever the address
	// space has room: reserve the whole span to find a base, then release
	// the reservation and map at exact addresses inside it. Nothing else runs
	// in the new team yet, so nobody can take the range in between.
	addr_t bias = 0;
	if (ehdr.e_type == RENGUIN_ET_DYN) {
		// R13b PR 5: an i386 image at the first free range from its base
		// up: the caller's base, randomized (i386 ASLR, renguin_load();
		// security model section 7)
		void* base = is32 ? (void*)i386Base : NULL;
		uint32 spec = is32 ? B_BASE_ADDRESS : B_RANDOMIZED_ANY_ADDRESS;
		if (is32 && isInterpreter) {
			// R16 PR 4: top-down below i386Base (nothing else runs in the
			// new team yet: the range stays free)
			addr_t slot = renguin_find_free_topdown(team->id, i386Base,
				kI386MmapBase, high - low);
			base = (void*)(slot != 0 ? slot : i386Fallback);
			spec = slot != 0 ? B_EXACT_ADDRESS : B_BASE_ADDRESS;
		}
		status = vm_reserve_address_range(team->id, &base, spec, high - low,
			0);
		if (status != B_OK) {
			ERROR("no room for a %#" B_PRIxADDR "-byte image\n", high - low);
			return status;
		}
		vm_unreserve_address_range(team->id, base, high - low);
		bias = (addr_t)base - low;
	} else if (!IS_USER_ADDRESS(low) || !IS_USER_ADDRESS(high - 1)) {
		ERROR("image at %#" B_PRIxADDR " is outside user space\n", low);
		return B_NOT_AN_EXECUTABLE;
	}
	// R13b: an i386 image lies wholly below the 32-bit top (PR 5: where
	// the loader put it)
	// (review of #136: with the bias of an image linked above the base,
	// "negative" in addr_t, high + bias wraps by design; the biased range
	// is what counts)
	const addr_t biasedLow = low + bias;
	const addr_t biasedHigh = high + bias;
	if (is32 && (biasedHigh > RENGUIN_I386_TOP || biasedHigh <= biasedLow
			|| ehdr.e_entry >= high || ehdr.e_entry < low)) {
		// review of #130, note 3: the entry lies inside the image
		ERROR("i386 image at %#" B_PRIxADDR "-%#" B_PRIxADDR " (entry %#"
			B_PRIx64 ") does not fit below 4 GiB\n", biasedLow, biasedHigh,
			(uint64)ehdr.e_entry + bias);
		return B_NOT_AN_EXECUTABLE;
	}

	const char* baseName = isInterpreter ? "linux_interp" : "linux_exe";
	for (int i = 0; i < ehdr.e_phnum; i++) {
		const renguin_phdr* phdr = program_header(phdrs, &ehdr, i);
		if (phdr->p_type != RENGUIN_PT_LOAD || phdr->p_memsz == 0)
			continue;
		status = map_segment(team->id, fd, phdr, bias, baseName, i);
		if (status != B_OK)
			return status;
	}

	// AT_PHDR: PT_PHDR if present, otherwise the PT_LOAD that contains the
	// program header table in the file.
	addr_t phdrAddress = 0;
	for (int i = 0; i < ehdr.e_phnum; i++) {
		const renguin_phdr* phdr = program_header(phdrs, &ehdr, i);
		if (phdr->p_type == RENGUIN_PT_PHDR) {
			phdrAddress = phdr->p_vaddr + bias;
			break;
		}
	}
	if (phdrAddress == 0) {
		for (int i = 0; i < ehdr.e_phnum; i++) {
			const renguin_phdr* phdr = program_header(phdrs, &ehdr, i);
			if (phdr->p_type == RENGUIN_PT_LOAD
				&& ehdr.e_phoff >= phdr->p_offset
				&& ehdr.e_phoff + (uint64)ehdr.e_phnum * fileEntrySize
					<= phdr->p_offset + phdr->p_filesz) {
				phdrAddress = phdr->p_vaddr + (ehdr.e_phoff - phdr->p_offset)
					+ bias;
				break;
			}
		}
	}

	info->is32 = is32;
	info->bias = bias;
	info->entry = ehdr.e_entry + bias;
	info->phdr = phdrAddress;
	info->phentsize = fileEntrySize;
	info->phnum = ehdr.e_phnum;
	info->low = low + bias;
	info->high = high + bias;
	return B_OK;
}


static image_id
register_linux_image(Team* team, int fd, const char* path, image_type type,
	const linux_image_info* info)
{
	extended_image_info imageInfo;
	memset(&imageInfo, 0, sizeof(imageInfo));
	imageInfo.basic_info.type = type;
	strlcpy(imageInfo.basic_info.name, path, sizeof(imageInfo.basic_info.name));
	imageInfo.basic_info.text = (void*)info->low;
	size_t size = info->high - info->low;
	imageInfo.basic_info.text_size = size > INT32_MAX ? INT32_MAX : (int32)size;
	imageInfo.text_delta = (ssize_t)info->bias;

	struct stat st;
	if (_kern_read_stat(fd, NULL, false, &st, sizeof(st)) == B_OK) {
		imageInfo.basic_info.device = st.st_dev;
		imageInfo.basic_info.node = st.st_ino;
	}

	return register_image(team, &imageInfo, sizeof(imageInfo));
}


//! Push a block of bytes onto the descending user stack, keeping sp valid.
static status_t
push_bytes(addr_t& sp, const void* data, size_t size)
{
	sp -= size;
	if (user_memcpy((void*)sp, data, size) != B_OK)
		return B_BAD_ADDRESS;
	return B_OK;
}


static status_t
push_value(addr_t& sp, uint64 value)
{
	return push_bytes(sp, &value, sizeof(value));
}


/*!	Builds the Linux initial process stack in the main thread's existing user
	stack area and returns the final (16-byte aligned) stack pointer in \a _sp.

	Layout, from high to low addresses: the argument and environment strings,
	the AT_EXECFN and AT_PLATFORM strings, 16 random bytes, then the aligned
	auxiliary vector, envp array, argv array and finally argc at the lowest
	address, which is where rsp points on entry. This is the layout of
	FreeBSD's linux_copyout_strings() / linux_fixup_elf() and Linux's
	create_elf_tables().
*/
static status_t
build_stack(Thread* thread, const foreign_exec_args* args,
	renguin_team* data, addr_t* _sp)
{
	Team* team = thread->team;
	const uint32 argCount = args->arg_count;
	const uint32 envCount = args->env_count;
	char* const* flatArgs = args->flat_args;
	char* const* argv = flatArgs;
	char* const* envp = flatArgs + argCount + 1;

	addr_t sp = thread->user_stack_base + thread->user_stack_size;

	// Reserve room so the strings never reach the very top.
	sp -= 16;

	// Copy strings, recording their user addresses. argCount and envCount
	// may be large, so the address arrays go on the heap, not the kernel
	// stack.
	addr_t* argvAddr = (addr_t*)malloc((argCount + 1) * sizeof(addr_t));
	addr_t* envpAddr = (addr_t*)malloc((envCount + 1) * sizeof(addr_t));
	if (argvAddr == NULL || envpAddr == NULL) {
		free(argvAddr);
		free(envpAddr);
		return B_NO_MEMORY;
	}
	MemoryDeleter argvDeleter(argvAddr);
	MemoryDeleter envpDeleter(envpAddr);

	// Pushed last to first, so that both lists read front to back in memory,
	// arguments below the environment, as on Linux (/proc/<pid>/cmdline and
	// environ are these ranges).
	addr_t envEnd = sp;
	for (uint32 i = envCount; i-- > 0;) {
		size_t len = strlen(envp[i]) + 1;
		if (push_bytes(sp, envp[i], len) != B_OK)
			return B_BAD_ADDRESS;
		envpAddr[i] = sp;
	}
	addr_t envStart = sp;
	for (uint32 i = argCount; i-- > 0;) {
		size_t len = strlen(argv[i]) + 1;
		if (push_bytes(sp, argv[i], len) != B_OK)
			return B_BAD_ADDRESS;
		argvAddr[i] = sp;
	}
	data->arg_start = sp;
	data->arg_end = envStart;
	data->env_start = envStart;
	data->env_end = envEnd;
	// batch 11: a normal user unless RENGUIN_ROOT=1 asks for root
	data->as_user = renguin_user_default();
	// batch 16: a new program has its user's capabilities again (as on
	// Linux, where root regains them at exec); R2: as far as the bounding
	// set, SECBIT_NOROOT and no_new_privs allow, which
	// renguin_exec_apply_creds() set before this
	for (uint32 i = 0; i < envCount; i++) {
		if (strcmp(envp[i], "RENGUIN_ROOT=1") == 0)
			data->as_user = false;
	}
	// package managers work on the root's system files and refuse to run
	// as a normal user ("apk": "Unable to open log: Permission denied")
	{
		const char* name = strrchr(args->path, '/');
		name = name != NULL ? name + 1 : args->path;
		if (strcmp(name, "apk") == 0 || strcmp(name, "apt") == 0
			|| strcmp(name, "apt-get") == 0 || strcmp(name, "dpkg") == 0
			|| strcmp(name, "pacman") == 0)
			data->as_user = false;
	}

	// The program's path as the Linux program sees it, for AT_EXECFN.
	char* execfn = (char*)malloc(B_PATH_NAME_LENGTH);
	if (execfn == NULL)
		return B_NO_MEMORY;
	MemoryDeleter execfnDeleter(execfn);
	strlcpy(execfn, args->path, B_PATH_NAME_LENGTH);
	renguin_host_to_linux_path(execfn);
	if (push_bytes(sp, execfn, strlen(execfn) + 1) != B_OK)
		return B_BAD_ADDRESS;
	addr_t execfnAddr = sp;

	static const char kPlatform[] = "x86_64";
	if (push_bytes(sp, kPlatform, sizeof(kPlatform)) != B_OK)
		return B_BAD_ADDRESS;
	addr_t platformAddr = sp;

	// 16 random bytes for AT_RANDOM (libc's stack guard and pointer guard).
	sp &= ~(addr_t)15;
	uint8 random[RENGUIN_AT_RANDOM_LEN];
	for (size_t i = 0; i < sizeof(random); i++)
		random[i] = (uint8)secure_random_value();
	if (push_bytes(sp, random, sizeof(random)) != B_OK)
		return B_BAD_ADDRESS;
	addr_t randomAddr = sp;

	// The auxiliary vector. AT_SYSINFO_EHDR names the vDSO (vdso.cpp); it
	// comes first, as on Linux, and is left out when there is none (the C
	// libraries then make system calls).
	struct { uint64 type; uint64 value; } aux[] = {
		{ data->vdso_base != 0 ? (uint64)RENGUIN_AT_SYSINFO_EHDR
			: (uint64)RENGUIN_AT_FLAGS, data->vdso_base },
		{ RENGUIN_AT_PHDR,		data->phdr },
		{ RENGUIN_AT_PHENT,		data->phentsize },
		{ RENGUIN_AT_PHNUM,		data->phnum },
		{ RENGUIN_AT_PAGESZ,	kLinuxPageSize },
		{ RENGUIN_AT_BASE,		data->interpreter_base },
		{ RENGUIN_AT_FLAGS,		0 },
		{ RENGUIN_AT_ENTRY,		data->entry },
		// R2: as the team's user namespace sees them
		{ RENGUIN_AT_UID,		renguin_uid_view(data, team->real_uid) },
		{ RENGUIN_AT_EUID,		renguin_uid_view(data, team->effective_uid) },
		{ RENGUIN_AT_GID,		renguin_gid_view(data, team->real_gid) },
		{ RENGUIN_AT_EGID,		renguin_gid_view(data, team->effective_gid) },
		// R2 review: Linux's bprm->secureexec (renguin_exec_apply_creds())
		{ RENGUIN_AT_SECURE,	data->secure_exec ? 1u : 0u },
		{ RENGUIN_AT_CLKTCK,	100 },
		{ RENGUIN_AT_HWCAP,		0 },
		{ RENGUIN_AT_HWCAP2,	0 },
		{ RENGUIN_AT_RANDOM,	randomAddr },
		{ RENGUIN_AT_PLATFORM,	platformAddr },
		{ RENGUIN_AT_EXECFN,	execfnAddr },
		{ RENGUIN_AT_NULL,		0 },
	};
	const int auxCount = sizeof(aux) / sizeof(aux[0]);

	// The final rsp must be 16-byte aligned. The vector below it holds:
	// argc(1) + argv(argCount) + NULL(1) + envp(envCount) + NULL(1)
	//   + auxv(auxCount * 2).
	size_t items = 1 + argCount + 1 + envCount + 1 + (size_t)auxCount * 2;
	addr_t vectorsStart = sp - items * sizeof(uint64);
	vectorsStart &= ~(addr_t)15;
	sp = vectorsStart + items * sizeof(uint64);

	// Push from the top of the vector region downward (reverse order).
	for (int i = auxCount - 1; i >= 0; i--) {
		if (push_value(sp, aux[i].value) != B_OK
			|| push_value(sp, aux[i].type) != B_OK) {
			return B_BAD_ADDRESS;
		}
	}
	if (push_value(sp, 0) != B_OK)					// envp terminator
		return B_BAD_ADDRESS;
	for (int i = envCount - 1; i >= 0; i--) {
		if (push_value(sp, envpAddr[i]) != B_OK)
			return B_BAD_ADDRESS;
	}
	if (push_value(sp, 0) != B_OK)					// argv terminator
		return B_BAD_ADDRESS;
	for (int i = argCount - 1; i >= 0; i--) {
		if (push_value(sp, argvAddr[i]) != B_OK)
			return B_BAD_ADDRESS;
	}
	if (push_value(sp, argCount) != B_OK)			// argc
		return B_BAD_ADDRESS;

	if ((sp & 15) != 0)
		ERROR("stack pointer %#" B_PRIxADDR " not 16-byte aligned\n", sp);

	*_sp = sp;
	return B_OK;
}


/*!	R13b: the initial stack of an i386 program, as Linux's
	create_elf_tables() lays it out for a compat task (FreeBSD's
	linux32_copyout_strings() and linux32_fixup_elf(), BSD-3-Clause, the
	model): strings, AT_RANDOM bytes, then 32-bit words for the auxiliary
	vector, envp, argv and argc, esp 16-byte aligned on argc. The stack is
	an area of its own below 4 GiB (the main thread's stack lies above).
*/
static status_t
build_stack32(Thread* thread, const foreign_exec_args* args,
	renguin_team* data, addr_t* _sp)
{
	static const size_t kStackSize = 8 * 1024 * 1024;
	Team* team = thread->team;
	// the top below RENGUIN_I386_TOP, as Linux's compat stack below 4 GiB;
	// i386 ASLR: up to 255 pages lower (the vDSO lies below that range,
	// vdso.cpp)
	void* base = (void*)(RENGUIN_I386_TOP - kStackSize
		- i386_random_offset());
	virtual_address_restrictions restrictions = {};
	restrictions.address = base;
	restrictions.address_specification = B_EXACT_ADDRESS;
	physical_address_restrictions physical = {};
	area_id area = create_area_etc(team->id, "linux_stack32", kStackSize,
		B_NO_LOCK, B_READ_AREA | B_WRITE_AREA, 0, 0, &restrictions,
		&physical, &base);
	if (area < 0)
		return area;
	data->stack32_base = (addr_t)base;

	const uint32 argCount = args->arg_count;
	const uint32 envCount = args->env_count;
	char* const* argv = args->flat_args;
	char* const* envp = args->flat_args + argCount + 1;
	addr_t sp = (addr_t)base + kStackSize - 16;

	uint32* argvAddr = (uint32*)malloc((argCount + 1) * sizeof(uint32));
	uint32* envpAddr = (uint32*)malloc((envCount + 1) * sizeof(uint32));
	if (argvAddr == NULL || envpAddr == NULL) {
		free(argvAddr);
		free(envpAddr);
		return B_NO_MEMORY;
	}
	MemoryDeleter argvDeleter(argvAddr);
	MemoryDeleter envpDeleter(envpAddr);

	addr_t envEnd = sp;
	for (uint32 i = envCount; i-- > 0;) {
		if (push_bytes(sp, envp[i], strlen(envp[i]) + 1) != B_OK)
			return B_BAD_ADDRESS;
		envpAddr[i] = (uint32)sp;
	}
	addr_t envStart = sp;
	for (uint32 i = argCount; i-- > 0;) {
		if (push_bytes(sp, argv[i], strlen(argv[i]) + 1) != B_OK)
			return B_BAD_ADDRESS;
		argvAddr[i] = (uint32)sp;
	}
	data->arg_start = sp;
	data->arg_end = envStart;
	data->env_start = envStart;
	data->env_end = envEnd;
	data->as_user = renguin_user_default();
	for (uint32 i = 0; i < envCount; i++) {
		if (strcmp(envp[i], "RENGUIN_ROOT=1") == 0)
			data->as_user = false;
	}

	char* execfn = (char*)malloc(B_PATH_NAME_LENGTH);
	if (execfn == NULL)
		return B_NO_MEMORY;
	MemoryDeleter execfnDeleter(execfn);
	strlcpy(execfn, args->path, B_PATH_NAME_LENGTH);
	renguin_host_to_linux_path(execfn);
	if (push_bytes(sp, execfn, strlen(execfn) + 1) != B_OK)
		return B_BAD_ADDRESS;
	uint32 execfnAddr = (uint32)sp;
	static const char kPlatform[] = "i686";
	if (push_bytes(sp, kPlatform, sizeof(kPlatform)) != B_OK)
		return B_BAD_ADDRESS;
	uint32 platformAddr = (uint32)sp;
	sp &= ~(addr_t)15;
	uint8 random[RENGUIN_AT_RANDOM_LEN];
	for (size_t i = 0; i < sizeof(random); i++)
		random[i] = (uint8)secure_random_value();
	if (push_bytes(sp, random, sizeof(random)) != B_OK)
		return B_BAD_ADDRESS;
	uint32 randomAddr = (uint32)sp;

	// R13b PR 5: AT_SYSINFO (__kernel_vsyscall) and AT_SYSINFO_EHDR first,
	// as Linux's ARCH_DLINFO_IA32, when the program has the i386 vDSO (the
	// C libraries make int $0x80 calls themselves without); AT_HWCAP is
	// CPUID 1's EDX, as Linux's ELF_HWCAP for i386
	uint32 aux[][2] = {
		{ data->vdso_base != 0 ? (uint32)RENGUIN_AT_SYSINFO
			: (uint32)RENGUIN_AT_FLAGS, (uint32)data->vdso_entry },
		{ data->vdso_base != 0 ? (uint32)RENGUIN_AT_SYSINFO_EHDR
			: (uint32)RENGUIN_AT_FLAGS, (uint32)data->vdso_base },
		{ RENGUIN_AT_PHDR,		(uint32)data->phdr },
		{ RENGUIN_AT_PHENT,		data->phentsize },
		{ RENGUIN_AT_PHNUM,		data->phnum },
		{ RENGUIN_AT_PAGESZ,	(uint32)kLinuxPageSize },
		{ RENGUIN_AT_BASE,		(uint32)data->interpreter_base },
		{ RENGUIN_AT_FLAGS,		0 },
		{ RENGUIN_AT_ENTRY,		(uint32)data->entry },
		{ RENGUIN_AT_UID,		renguin_uid_view(data, team->real_uid) },
		{ RENGUIN_AT_EUID,		renguin_uid_view(data, team->effective_uid) },
		{ RENGUIN_AT_GID,		renguin_gid_view(data, team->real_gid) },
		{ RENGUIN_AT_EGID,		renguin_gid_view(data, team->effective_gid) },
		{ RENGUIN_AT_SECURE,	data->secure_exec ? 1u : 0u },
		{ RENGUIN_AT_CLKTCK,	100 },
		{ RENGUIN_AT_HWCAP,		gCPU[0].arch.feature[FEATURE_COMMON] },
		{ RENGUIN_AT_HWCAP2,	0 },
		{ RENGUIN_AT_RANDOM,	randomAddr },
		{ RENGUIN_AT_PLATFORM,	platformAddr },
		{ RENGUIN_AT_EXECFN,	execfnAddr },
		{ RENGUIN_AT_NULL,		0 },
	};
	const int auxCount = sizeof(aux) / sizeof(aux[0]);
	size_t items = 1 + argCount + 1 + envCount + 1 + (size_t)auxCount * 2;
	addr_t vectorsStart = (sp - items * sizeof(uint32)) & ~(addr_t)15;
	sp = vectorsStart + items * sizeof(uint32);
	uint32 word;
	for (int i = auxCount - 1; i >= 0; i--) {
		word = aux[i][1];
		if (push_bytes(sp, &word, 4) != B_OK)
			return B_BAD_ADDRESS;
		word = aux[i][0];
		if (push_bytes(sp, &word, 4) != B_OK)
			return B_BAD_ADDRESS;
	}
	word = 0;
	if (push_bytes(sp, &word, 4) != B_OK)
		return B_BAD_ADDRESS;
	for (int i = envCount - 1; i >= 0; i--) {
		if (push_bytes(sp, &envpAddr[i], 4) != B_OK)
			return B_BAD_ADDRESS;
	}
	if (push_bytes(sp, &word, 4) != B_OK)
		return B_BAD_ADDRESS;
	for (int i = argCount - 1; i >= 0; i--) {
		if (push_bytes(sp, &argvAddr[i], 4) != B_OK)
			return B_BAD_ADDRESS;
	}
	word = argCount;
	if (push_bytes(sp, &word, 4) != B_OK)
		return B_BAD_ADDRESS;
	*_sp = sp;
	return B_OK;
}


/*!	Opens the program's ELF interpreter. A Linux interpreter path is resolved
	inside the Linux root first (following symlinks there), then as a plain
	Haiku path. Returns a kernel FD.
*/
/*!	\a fd if it is a regular file; otherwise closed, and EACCES, as
	Linux's open_exec() (step 2c review: an interpreter that is a device
	would be read and mapped, also one a confined team may not open)
*/
static int
regular_or_refused(int fd)
{
	if (fd < 0)
		return fd;
	struct stat st;
	status_t status = vfs_read_stat(fd, NULL, false, &st, true);
	if (status == B_OK && S_ISREG(st.st_mode))
		return fd;
	_kern_close(fd);
	return status != B_OK ? status : B_PERMISSION_DENIED;
}


static int
open_interpreter(const char* interpreter, bool haveLinuxRoot,
	const char* root, char* hostPath, size_t hostPathSize,
	renguin_mntns* mntns)
{
	if (mntns != NULL) {
		// R3a: inside a mount namespace, the walk by vnode (a noexec
		// mount refuses it, as Linux's open_exec())
		struct vnode* vnode;
		uint32 mountFlags;
		status_t status = renguin_ns_exec_resolve_in(mntns, interpreter,
			&vnode, &mountFlags);
		if (status != B_OK)
			return status;
		strlcpy(hostPath, interpreter, hostPathSize);
		int fd = renguin_ns_node_fd(vnode);
		vfs_put_vnode(vnode);
		return fd;
	}
	if (haveLinuxRoot
		&& renguin_resolve_in_root_of(root, interpreter,
			RENGUIN_PATH_FOLLOW_LEAF, hostPath, hostPathSize) == B_OK) {
		int fd = _kern_open(-1, hostPath, O_RDONLY, 0);
		if (fd >= 0)
			return regular_or_refused(fd);
	}

	strlcpy(hostPath, interpreter, hostPathSize);
	return regular_or_refused(_kern_open(-1, hostPath, O_RDONLY, 0));
}


/*!	PR #103 review (finding 6): Linux's would_dump(): whether the team's
	effective user may read the image it executes (a --x program is not
	dumpable). Host IDs; uid 0 reads everything.
*/
static bool
image_readable(Team* team, int fd)
{
	struct stat st;
	if (vfs_read_stat(fd, NULL, false, &st, true) != B_OK)
		return false;
	uid_t uid;
	gid_t gid;
	{
		TeamLocker teamLocker(team);
		uid = team->effective_uid;
		gid = team->effective_gid;
	}
	if (uid == 0)
		return true;
	if (st.st_uid == uid)
		return (st.st_mode & S_IRUSR) != 0;
	if (st.st_gid == gid)
		return (st.st_mode & S_IRGRP) != 0;
	return (st.st_mode & S_IROTH) != 0;
}


status_t
renguin_load(foreign_exec_args* args)
{
	Team* team = args->team;
	Thread* thread = args->thread;

	renguin_reload_trace_settings();

	// Linux's default open-file limit is 1024 (RLIMIT_NOFILE soft limit;
	// Haiku starts teams with 256). Chromium moves descriptors to 512 and
	// up with F_DUPFD_CLOEXEC at start-up, which failed with EINVAL.
	if (team->io_context != NULL
		&& team->io_context->table_size < 1024) {
		vfs_resize_fd_table(team->io_context, 1024);
	}

	renguin_team* data = (renguin_team*)malloc(sizeof(renguin_team));
	if (data == NULL)
		return B_NO_MEMORY;
	memset(data, 0, sizeof(*data));
	MemoryDeleter dataDeleter(data);
	// R1b: a failed load gives up the chain reference that
	// renguin_exec_take() moves into the data, with the data.
	struct ConfinementPutter {
		renguin_team* data;
		~ConfinementPutter()
		{
			if (data != NULL)
				renguin_confinement_put(&data->initial_confinement);
		}
	} confinementPutter = { data };
	data->brk_area = -1;
	data->app_image = -1;
	strlcpy(data->exe_path, args->path, sizeof(data->exe_path));
	data->umask = args->umask & 0777;
	renguin_proc_init_team(data);
	renguin_timers_init(data);

	// batch 14: the root a chroot()ed team had before execve(); batch 17
	// (R1a): the exec'ing thread's confinement, which the new program's
	// main thread keeps (section 3.1), and the refusal of a native image
	// that a confined exec claimed (renguin_probe()): such an image is
	// never started, the team ends here as by SIGSEGV (the exec is past its
	// point of no return; execve() refuses it with EACCES first).
	renguin_exec_creds creds;
	if (renguin_exec_take(team->id, data->root, sizeof(data->root),
			&data->initial_confinement, &creds) == B_NOT_ALLOWED) {
		renguin_exec_refused(team, "a confined thread");
		return B_NOT_ALLOWED;
	}
	// R2 (security model section 4.2): the user namespace stays across the
	// exec (userns.cpp's membership); set-uid and set-gid bits and the
	// capabilities are decided on the image the kernel opened.
	data->userns = renguin_userns_member(team->id);
	// R3a: and so does the mount namespace; /proc/self/exe is the image's
	// vnode there (taken when the load succeeds, below)
	data->mntns = renguin_mntns_member(team->id);
	// R4: and so do the PID namespaces and the team's number
	renguin_pidns_entered(data, team->id);
	renguin_simplens_entered(data, team->id);
	data->exe_vnode = NULL;
	data->exe_mount_flags = creds.mount_flags;
	// R13b: personality() stays across the exec (Linux clears only flags
	// that Renguin does not accept)
	data->persona = creds.valid ? creds.persona : RENGUIN_PER_LINUX;
	// R19: and so does oom_score_adj (0 for a program a native one starts)
	data->oom_score_adj = creds.valid ? creds.oom_score_adj : 0;
	data->oom_score_adj_min = creds.valid ? creds.oom_score_adj_min : 0;
	// PR #103 review (finding 3): from the decision whether the team is
	// traced (renguin_exec_apply_creds() ignores set-uid bits then) through
	// the commit of its credentials and data, no ATTACH or TRACEME
	MutexLocker credLocker(renguin_exec_cred_lock(team->id));
	renguin_exec_apply_creds(team, data, &creds, args->fd);
	// R13b (review of #129, point 2): a set-id exec clears Linux's
	// PER_CLEAR_ON_SETID flags, as begin_new_exec() does for a secure exec
	// (none can be set today: personality() refuses every flag)
	if (data->secure_exec)
		data->persona &= ~RENGUIN_PER_CLEAR_ON_SETID;
	// R7: a set-uid or set-gid program is not dumpable (Linux's
	// suid_dumpable 0): only CAP_SYS_PTRACE may trace it. PR #103 review
	// (finding 6): nor is one its user may execute but not read (Linux's
	// would_dump())
	data->not_dumpable = data->secure_exec || !image_readable(team, args->fd);
	struct stat rootStat;
	data->have_linux_root = vfs_read_stat(-1, data->root[0] != '\0'
			? data->root : RENGUIN_LINUX_ROOT, true, &rootStat, true) == B_OK
		&& S_ISDIR(rootStat.st_mode);
	if (data->have_linux_root) {
		data->root_device = rootStat.st_dev;
		data->root_node = rootStat.st_ino;
	}

	linux_image_info executable;
	// i386 ASLR (batch 18): an i386 team's PIE program and its mmap()
	// range (the interpreter first) start at random page offsets
	data->mmap32_base = kI386MmapBase + i386_random_offset();
	// R16 PR 4: top-down below this (the interpreter first)
	data->mmap32_top = kI386MmapTop - i386_random_offset();
	status_t status = load_elf_image(team, args->fd, false, false,
		kI386ProgramBase + i386_random_offset(), 0, &executable);
	if (status != B_OK)
		return status;

	data->executable_base = executable.bias;
	data->entry = executable.entry;
	data->phdr = executable.phdr;
	data->phentsize = executable.phentsize;
	data->phnum = executable.phnum;

	addr_t entry = executable.entry;

	if (executable.interpreter[0] != '\0') {
		char* hostPath = (char*)malloc(B_PATH_NAME_LENGTH);
		if (hostPath == NULL)
			return B_NO_MEMORY;
		MemoryDeleter hostPathDeleter(hostPath);

		int fd = open_interpreter(executable.interpreter,
			data->have_linux_root, data->root, hostPath, B_PATH_NAME_LENGTH,
			data->mntns);
		if (fd < 0) {
			ERROR("\"%s\" needs the Linux interpreter %s, which is missing. "
				"Install a Linux userland in " RENGUIN_LINUX_ROOT "\n",
				args->path, executable.interpreter);
			return B_MISSING_LIBRARY;
		}
		FileDescriptorCloser fdCloser(fd);

		linux_image_info interpreter;
		status = load_elf_image(team, fd, true, executable.is32,
			data->mmap32_top, data->mmap32_base, &interpreter);
		if (status != B_OK) {
			ERROR("loading interpreter %s failed: %s\n", hostPath,
				strerror(status));
			return status;
		}
		data->interpreter_base = interpreter.bias;
		data->interpreter_entry = interpreter.entry;
		entry = interpreter.entry;

		register_linux_image(team, fd, hostPath, B_LIBRARY_IMAGE,
			&interpreter);
	}

	// The program break starts on the page after the executable.
	data->brk_start = executable.high;
	data->brk_current = data->brk_start;
	data->brk_mapped_end = data->brk_start;

	// R13b: an i386 program: its ABI is the image's class, never the
	// personality (review of #129); PR 5: the i386 vDSO, a stack below
	// 4 GiB
	data->ia32 = executable.is32;
	if (data->ia32) {
		data->vdso_base = renguin_map_vdso32(team, &data->vdso_entry);
		status = build_stack32(thread, args, data, &args->stack_pointer);
	} else {
		data->vdso_base = renguin_map_vdso(team);
		status = build_stack(thread, args, data, &args->stack_pointer);
	}
	if (status != B_OK)
		return status;
	args->entry = entry;

	// Register the program as the team's app image. Besides making it
	// visible to the debugger and to Haiku's process tools, this lets
	// renguin_enter_userspace() complete a load_image(B_WAIT_TILL_LOADED),
	// which runtime_loader normally does.
	data->app_image = register_linux_image(team, args->fd, args->path,
		B_APP_IMAGE, &executable);

	renguin_team_threads_init(data);
	// security review of R3a: /proc/self/exe keeps the image's vnode with
	// a reference, as Linux's mm->exe_file does, so that it is never
	// looked up again by a (device, inode) pair that may name another file
	// by then
	if (vfs_get_vnode_from_fd(args->fd, true, &data->exe_vnode) != B_OK)
		data->exe_vnode = NULL;
	confinementPutter.data = NULL;
	team->personality_data = dataDeleter.Detach();
	// R7: a traced thread reports the exec when it first enters the new
	// program (PTRACE_EVENT_EXEC or the legacy SIGTRAP)
	renguin_ptrace_exec(team, thread);
	// PR #103 review (finding 3), belt and braces: a set-uid program never
	// runs traced (the lock above should make this impossible)
	if (data->secure_exec && renguin_ptrace_team_traced(team->id)) {
		dprintf("renguin: team %" B_PRId32 ": a traced set-uid program; "
			"killed\n", team->id);
		Signal signal(SIGKILL, SI_USER, B_OK, team->id);
		send_signal_to_team_id(team->id, signal, 0);
	}
	credLocker.Unlock();
	TRACE("loaded \"%s\": entry %#" B_PRIxADDR ", sp %#" B_PRIxADDR
		", interpreter base %#" B_PRIxADDR "\n", args->path, args->entry,
		args->stack_pointer, data->interpreter_base);
	return B_OK;
}


status_t
renguin_enter_userspace(Thread* thread, addr_t entry, addr_t stackPointer)
{
	renguin_team* data = (renguin_team*)thread->team->personality_data;

	// If a parent started us with load_image(), it is waiting until the
	// program has been loaded; runtime_loader reports that through
	// _kern_image_relocated() on the app image. Do the same. This also
	// suspends the thread until the parent resumes it, which is what
	// load_image() callers expect.
	if (data != NULL && data->app_image >= 0)
		_user_image_relocated(data->app_image);

	// Initialize the thread's user_thread block, as Haiku's enter_userspace()
	// does for native threads (thread.cpp). The kernel's signal code reads
	// it, e.g. defer_signals. Linux programs never look at it.
	if (thread->user_thread != NULL
		&& user_memset(thread->user_thread, 0, sizeof(user_thread)) != B_OK) {
		return B_BAD_ADDRESS;
	}

	// Linux entry state (linux_exec_setregs()): rsp -> argc, rdx = 0 (no
	// dynamic-linker exit hook), all other general registers 0, FS/GS base 0,
	// clean flags. The FPU state is the initial one, loaded on the way out
	// (x86_return_to_userland(), see renguin_reset_fpu_state() below).
	iframe frame = {};
	frame.type = IFRAME_TYPE_SYSCALL;
	frame.ip = entry;
	// R13b: an i386 program starts in the 32-bit user code segment, with
	// the flat user data segment in DS and ES (the kernel keeps them so at
	// every switch to a foreign thread, arch_thread_context_switch(); this
	// thread may not have been switched to since)
	frame.cs = data != NULL && data->ia32 ? USER32_CODE_SELECTOR
		: USER_CODE_SELECTOR;
	if (data != NULL && data->ia32) {
		asm volatile("movw %w0, %%ds; movw %w0, %%es"
			: : "r"(USER_DATA_SELECTOR));
	}
	// R13b PR 4: no GDT TLS entries, no LDT, null FS and GS, as a new
	// program on Linux; the context switch keeps an i386 thread's from now
	// on (ia32_segments.cpp)
	x86_ia32_reset_segments(thread, data != NULL && data->ia32);
	frame.flags = X86_EFLAGS_RESERVED1 | X86_EFLAGS_INTERRUPT;
	frame.sp = stackPointer;
	frame.ss = USER_DATA_SELECTOR;

	// Linux clears FS/GS base; libc sets FS via arch_prctl() during startup.
	thread->user_local_storage = 0;
	thread->arch_info.user_gs_base = 0;
	// A new program starts with the initial FPU state, not whatever the
	// thread last saved (it may have run a native program before).
	renguin_reset_fpu_state(thread);

	x86_initial_return_to_userland(thread, &frame);
	return B_OK;
}


void
renguin_team_released(Team* team)
{
	// batch 14: the team's pending chroot() root, unless this release
	// comes before the load of a Linux program (renguin_exec_claim()).
	// A native exec releases the personality here for good: ~Team will
	// not call this again, so its entry must go now (path.cpp).
	bool loading = renguin_exec_release_root(team->id,
		team->state >= TEAM_STATE_SHUTDOWN);
	// R2: the user namespace membership goes with the team, or when it
	// leaves the personality; a Linux program's exec keeps it
	if (!loading) {
		renguin_userns_team_gone(team->id);
		renguin_mntns_team_gone(team->id);
		// R4: a dying team's pid stays for its parent's wait; pid 1's
		// death ends its namespace
		// (a fork()ed team is TEAM_STATE_BIRTH until it executes, and a
		// team that ran goes through TEAM_STATE_SHUTDOWN to
		// TEAM_STATE_DEATH: one released still in TEAM_STATE_BIRTH never
		// started, its fork failed after the hook; review fix round 2)
		renguin_pidns_team_gone(team->id,
			team->state >= TEAM_STATE_SHUTDOWN || team->num_threads == 0,
			team->state == TEAM_STATE_BIRTH);
		renguin_simplens_team_gone(team->id);
	}
	// R7: an ending team: as a tracee its end is reported, as a tracer its
	// tracees are let go (an exec keeps both; a native program's exec
	// detaches it in renguin_native_exec_allowed())
	if (team->state >= TEAM_STATE_SHUTDOWN || team->num_threads == 0) {
		renguin_ptrace_team_gone(team, true,
			team->state == TEAM_STATE_BIRTH);
	}

	renguin_team* data = (renguin_team*)team->personality_data;
	if (data != NULL) {
		renguin_trace_team_released(data);
		renguin_team_threads_free(data);
		renguin_scratch_team_free(data);	// PR #101
		// R7: taken away under the team's lock, under which another
		// team's renguin_ptrace_may_access() reads it and its chains (the
		// steps above still find it through the team)
		{
			TeamLocker teamLocker(team);
			team->personality_data = NULL;
		}
		renguin_confinement_put(&data->initial_confinement);
		if (data->exe_vnode != NULL)
			vfs_put_vnode(data->exe_vnode);
		// R6: its clone(CLONE_FS) share, if any (exec and end leave it)
		renguin_fs_share_leave(data);
		free(data);
	}
}

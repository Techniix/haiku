/*
 * Copyright 2003-2013, Axel Dörfler, axeld@pinc-software.de.
 * Distributed under the terms of the MIT License.
 */


#include "menu.h"
#include "loader.h"
#include "load_driver_settings.h"

#include <boot/stage2.h>
#include <boot/vfs.h>
#include <boot/platform.h>
#include <boot/heap.h>
#include <boot/loader_state.h>

#include <algorithm>
#include <boot/PathBlocklist.h>
#include <boot/stdio.h>
#include <distro_name.h>
#include <system_revision.h>

#include "file_systems/packagefs/packagefs.h"


//#define TRACE_MAIN
#ifdef TRACE_MAIN
#	define TRACE(x) dprintf x
#else
#	define TRACE(x) ;
#endif


void *__dso_handle;


extern "C" int
main(stage2_args *args)
{
	TRACE(("boot(): enter\n"));

	if (heap_init(args) < B_OK)
		panic("Could not initialize heap!\n");

	TRACE(("boot(): heap initialized...\n"));

	// set debug syslog default
#if KDEBUG_ENABLE_DEBUG_SYSLOG
	gKernelArgs.keep_debug_output_buffer = true;
	gKernelArgs.previous_debug_size = true;
		// used as a boolean indicator until initialized for the kernel
#endif

	add_stage2_driver_settings(args);

	platform_init_video();

	// the main platform dependent initialisation
	// has already taken place at this point.

	if (vfs_init(args) < B_OK)
		panic("Could not initialize VFS!\n");

	dprintf("Welcome to the " DISTRO_NAME " boot loader!\n");
		// The revision is that of the Haiku sources the system is built
		// from (the nearest upstream hrev tag), so it keeps its name.
	dprintf("Haiku revision: %s\n", get_haiku_revision());

	bool mountedAllVolumes = false;

	BootVolume bootVolume;
	PathBlocklist pathBlocklist;

	// The menu is shown if there is nothing to boot, if the user asked for
	// it (a key held at boot), or if the boot volume's settings ask for a
	// menu with a timeout ("boot_menu_timeout" in the kernel settings file).
	// Only the last one counts down to booting on its own.
	bool showMenu = get_boot_file_system(args, bootVolume) != B_OK
		|| (platform_boot_options() & BOOT_OPTION_MENU) != 0;
	int32 menuTimeout = 0;

	// Renga (boot loader batch A): the boot state may ask for the menu:
	// after two starts that never reached the desktop (the recovery menu,
	// which counts down to the last working system state), or because
	// "Restart into..." left a one-shot choice for this start.
	loader_state_request stateRequest = loader_state_load(bootVolume);

	if (!showMenu) {
		menuTimeout = boot_menu_timeout(bootVolume);
		showMenu = menuTimeout > 0;

		switch (stateRequest) {
			case LOADER_STATE_RECOVERY:
				showMenu = true;
				menuTimeout = std::max(menuTimeout, kRecoveryMenuTimeout);
				break;
			case LOADER_STATE_MENU:
				// shown until the user picks something
				showMenu = true;
				menuTimeout = 0;
				break;
			case LOADER_STATE_SYSTEM:
				// the menu finds the other systems; its default is the
				// chosen one, started after a short countdown
				showMenu = true;
				menuTimeout = 1;
				break;
			case LOADER_STATE_STATE:
				loader_state_apply_next_state(bootVolume);
				break;
			case LOADER_STATE_NOTHING:
				break;
		}
	}

	if (showMenu) {
		if (!bootVolume.IsValid())
			puts("\tno boot path found, scan for all partitions...\n");

		if (mount_file_systems(args) < B_OK) {
			// That's unfortunate, but we still give the user the possibility
			// to insert a CD-ROM or just rescan the available devices
			puts("Could not locate any supported boot devices!\n");
		}

		// ToDo: check if there is only one bootable volume!

		mountedAllVolumes = true;

		if (user_menu(bootVolume, pathBlocklist, menuTimeout) < B_OK) {
			// user requested to quit the loader
			goto out;
		}
	}

	if (bootVolume.IsValid()) {
		// we got a volume to boot from!

		// TODO: fix for riscv64
#ifndef __riscv
		load_driver_settings(args, bootVolume.RootDirectory());
#endif
		// Renga, driver choice (docs/design/driver-choice.md 4.5): the
		// starts since the last one that reached the desktop. With a driver
		// switch "at next restart" pending, one unconfirmed start makes the
		// kernel apply the previous driver policy; two apply the default
		// drivers.
		{
			char bootInfo[64];
			snprintf(bootInfo, sizeof(bootInfo), "failed_starts %" B_PRIu32
				"\n", loader_state_failed_starts());
			add_preloaded_driver_settings("driver_policy_boot", bootInfo);
		}
		status_t status;
		while ((status = load_kernel(args, bootVolume)) < B_OK) {
			// loading the kernel failed, so let the user choose another
			// volume to boot from until it works
			bootVolume.Unset();

			if (!mountedAllVolumes) {
				// mount all other file systems, if not already happened
				if (mount_file_systems(args) < B_OK)
					panic("Could not locate any supported boot devices!\n");

				mountedAllVolumes = true;
			}

			if (user_menu(bootVolume, pathBlocklist) != B_OK
				|| !bootVolume.IsValid()) {
				// user requested to quit the loader
				goto out;
			}
		}

		// if everything is okay, continue booting; the kernel
		// is already loaded at this point and we definitely
		// know our boot volume, too
		if (status == B_OK) {
			// Renga: count this start (boot state, see loader_state.cpp);
			// the desktop confirms it ("bootstate boot")
			loader_state_record_start(bootVolume);

			if (bootVolume.IsPackaged()) {
				packagefs_apply_path_blocklist(bootVolume.SystemDirectory(),
					pathBlocklist);
			}

			register_boot_file_system(bootVolume);

			if ((platform_boot_options() & BOOT_OPTION_DEBUG_OUTPUT) == 0)
				platform_switch_to_logo();

			load_modules(args, bootVolume);

			gKernelArgs.ucode_data = NULL;
			gKernelArgs.ucode_data_size = 0;
			platform_load_ucode(bootVolume);

			// TODO: fix for riscv64
#ifndef __riscv
			// apply boot settings
			apply_boot_settings();
#endif

			// set up kernel args version info
			gKernelArgs.kernel_args_size = sizeof(kernel_args);
			gKernelArgs.version = CURRENT_KERNEL_ARGS_VERSION;
			if (gKernelArgs.ucode_data == NULL)
				gKernelArgs.kernel_args_size = kernel_args_size_v1;

			// clone the boot_volume KMessage into kernel accessible memory
			// note, that we need to 8-byte align the buffer and thus allocate
			// 7 more bytes
			void* buffer = kernel_args_malloc(gBootParams.ContentSize() + 7);
			if (!buffer) {
				panic("Could not allocate memory for the boot volume kernel "
					"arguments");
			}

			buffer = (void*)(((addr_t)buffer + 7) & ~(addr_t)0x7);
			memcpy(buffer, gBootParams.Buffer(), gBootParams.ContentSize());
			gKernelArgs.boot_volume = buffer;
			gKernelArgs.boot_volume_size = gBootParams.ContentSize();

			platform_cleanup_devices();
				// Further cleanup (e.g. heap_release) is the platform's responsibility.

			platform_start_kernel();
		}
	}

out:
	heap_release();
	return 0;
}

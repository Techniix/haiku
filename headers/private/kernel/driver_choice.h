/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */
#ifndef _KERNEL_DRIVER_CHOICE_H
#define _KERNEL_DRIVER_CHOICE_H


/*!	Driver choice (docs/design/driver-choice.md, relay M-12/M-13): what a
	driver declares about itself, the kernel's decision (driver_policy.cpp)
	and the generic syscall the tools use. Add-only.
*/


#include <SupportDefs.h>

#include <driver_policy.h>


#include <driver_choice_info.h>


// #pragma mark - generic syscall (userland: libdriverchoice, drivers)


#define DRIVER_POLICY_SYSCALLS		"driver_policy"
#define DRIVER_POLICY_SYSCALLS_VERSION	1

enum {
	DRIVER_POLICY_GET_BINDINGS = 1,	// (driver_policy_binding_list*)
	DRIVER_POLICY_RELOAD,			// (NULL): read the policy file again
	DRIVER_POLICY_GET_STATE			// (driver_policy_state_info*)
};

#define DRIVER_POLICY_NAME_LENGTH	32

/*!	A device a driver runs, as the policy decided it. */
typedef struct {
	char					driver[DRIVER_POLICY_NAME_LENGTH];
	char					kind[16];
	char					driver_version[DRIVER_POLICY_NAME_LENGTH];
	driver_policy_device	device;
	int32					reason;		// driver_policy_reason
} driver_policy_binding;

typedef struct {
	uint32					count;		// in: entries room; out: total
	driver_policy_binding*	bindings;
} driver_policy_binding_list;

typedef struct {
	int32		policy_valid;		// 0: the file did not validate
	int32		policy_present;
	int32		using_previous;		// an interrupted switch was undone
	int32		native_only;		// safe mode options
	int32		default_drivers;
} driver_policy_state_info;


#ifdef _KERNEL_MODE

#ifdef __cplusplus
extern "C" {
#endif

void		driver_policy_init(void);

/*!	Decision point 1 (pci_reserve_device()): may \a driver reserve the PCI
	device? Logs the binding (or the refusal, once) and records it for
	DRIVER_POLICY_GET_BINDINGS. B_OK or B_NOT_ALLOWED.
*/
status_t	driver_policy_check_pci(const char* driver, uint8 domain,
				uint8 bus, uint8 device, uint8 function, uint16 vendorID,
				uint16 deviceID, uint16 subsystemVendorID,
				uint16 subsystemID);
void		driver_policy_released_pci(const char* driver, uint8 domain,
				uint8 bus, uint8 device, uint8 function);

// legacy_drivers.cpp
const driver_choice_info* legacy_driver_choice_info(const char* name);
bool		legacy_driver_installed(const char* name);

#ifdef __cplusplus
}
#endif

#endif	// _KERNEL_MODE


#endif	// _KERNEL_DRIVER_CHOICE_H

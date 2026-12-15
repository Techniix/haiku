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
	DRIVER_POLICY_GET_STATE,		// (driver_policy_state_info*)
	DRIVER_POLICY_UNBIND,			// (driver_policy_driver_request*):
									// stop a driver (B_BUSY while one of its
									// devices is open)
	DRIVER_POLICY_REPROBE			// (driver_policy_driver_request*): load
									// a driver again, so that it takes the
									// devices the policy now gives it
};

#define DRIVER_POLICY_NAME_LENGTH	64
	// new-style module names reach about 50 characters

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

/*!	UNBIND and REPROBE (design 4.4, 4.5). A legacy driver is stopped and
	loaded as a whole (\c location is ignored). A new-style module (its
	name has a '/') is unbound from, and the device re-probed at, the PCI
	\c location ("0000:00:1d.0").
*/
typedef struct {
	char					driver[DRIVER_POLICY_NAME_LENGTH];
	char					location[DRIVER_POLICY_MAX_LOCATION];
} driver_policy_driver_request;

typedef struct {
	int32		policy_valid;		// 0: the file did not validate
	int32		policy_present;
	int32		using_previous;		// an interrupted switch was undone
	int32		native_only;		// safe mode options
	int32		default_drivers;	// (also after two unconfirmed starts)
	int32		failed_starts;		// the boot loader's count of starts
									// that did not reach the desktop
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

/*!	Decision point 2 (device_node::_FindBestDriver()): may the new-style
	driver \a module run the PCI device? Its declaration is read from the
	module's image. \a record: it is bound now (log and keep the binding);
	otherwise only refusals are logged. \a chosenModulePresent: whether a
	chosen new-style module is among the device's candidates.
*/
status_t	driver_policy_check_module(const char* module, uint8 domain,
				uint8 bus, uint8 device, uint8 function, uint16 vendorID,
				uint16 deviceID, uint16 subsystemVendorID,
				uint16 subsystemID, bool hasSubsystem, bool record,
				bool chosenModulePresent);

/*!	Which copy of legacy driver \a driver runs (a driver_policy_copy;
	the system's when the policy names none, or in "Default drivers" safe
	mode). Used by add_driver() and the driver events (design 3.4).
*/
int32		driver_policy_copy_for(const char* driver);

/*!	Whether the policy chooses a new-style module for the PCI device (the
	device manager then looks again with that module absent if no
	candidate was allowed).
*/
bool		driver_policy_pci_chosen_is_module(uint8 domain, uint8 bus,
				uint8 device, uint8 function, uint16 vendorID,
				uint16 deviceID, uint16 subsystemVendorID,
				uint16 subsystemID, bool hasSubsystem);

/*!	Subsystem IDs of a PCI device node (header type 0 only; add-only
	attributes, set by the PCI bus manager).
*/
#define DRIVER_CHOICE_PCI_SUBVENDOR_ATTR	"pci/subsystem vendor"	// uint16
#define DRIVER_CHOICE_PCI_SUBSYSTEM_ATTR	"pci/subsystem id"		// uint16

// module.cpp
status_t	module_get_image_symbol(const char* name, const char* symbol,
				void** _value);

// legacy_drivers.cpp
const driver_choice_info* legacy_driver_choice_info(const char* name);
bool		legacy_driver_installed(const char* name);
status_t	legacy_driver_unbind(const char* name);
status_t	legacy_driver_reprobe(const char* name);

// device_manager.cpp
status_t	device_manager_policy_unbind(const char* module,
				const char* location);
status_t	device_manager_policy_reprobe(const char* location);

#ifdef __cplusplus
}
#endif

#endif	// _KERNEL_MODE


#endif	// _KERNEL_DRIVER_CHOICE_H

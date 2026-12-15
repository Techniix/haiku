/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */
#ifndef _DRIVER_CHOICE_H
#define _DRIVER_CHOICE_H


/*!	libdriverchoice: reads and writes the driver policy, and switches the
	driver of a device (docs/design/driver-choice.md sections 3.3, 4.5,
	4.7). The drivers command and the Control Panel page use it; nothing
	else writes ~/config/settings/kernel/drivers/driver_policy.

	Every write is validated with the kernel's own interpreter
	(driver_policy.h) before it replaces the file, and replaces it
	atomically.
*/


#include <string>
#include <vector>

#include <SupportDefs.h>

#include <driver_choice.h>


namespace DriverChoice {


struct DeviceEntry {
	std::vector<std::string>	key;		// "pci", "1234", "11e8", "at", ...
	driver_policy_device		device;
	std::string					state;		// "chosen" or "disabled"
	std::string					driver;
	std::string					since;
	std::string					reason;
};

struct DriverEntry {
	std::string					name;
	std::string					copy;		// "system", "non-packaged", "user"
};


class Policy {
public:
								Policy();

			status_t			Load();
				// a missing file is an empty policy
			status_t			Save() const;
				// validates, keeps nothing else; B_BAD_DATA if invalid

			std::string			Text() const;

			DeviceEntry*		FindDevice(const char* location);
			const DriverEntry*	FindDriver(const char* name) const;

			void				SetDevice(const std::vector<std::string>& key,
									const char* state, const char* driver,
									const char* reason);
			bool				RemoveDevice(const char* location);
			void				SetCopy(const char* driver, const char* copy);

			const std::vector<DeviceEntry>& Devices() const
									{ return fDevices; }
			const std::vector<DriverEntry>& Drivers() const
									{ return fDrivers; }

private:
			std::vector<DeviceEntry> fDevices;
			std::vector<DriverEntry> fDrivers;
};


// Paths (in ~/config/settings/kernel/drivers)
std::string		PolicyPath();
std::string		PreviousPath();
std::string		MarkerPath();
const char*		HistoryPath();
					// /boot/system/var/log/drivers.log

// The kernel (driver_policy generic syscall)
status_t		GetBindings(std::vector<driver_policy_binding>& bindings);
status_t		GetState(driver_policy_state_info& state);
status_t		Reload();
status_t		Unbind(const char* driver, const char* location);
status_t		Reprobe(const char* driver, const char* location);

bool			IsModule(const char* driver);
					// new-style module names have a '/'

// History (design 4.7): one line per change.
void			AddHistory(const char* device, const char* oldDriver,
					const char* newDriver, const char* what,
					const char* result);


struct SwitchResult {
	bool			live;			// false: takes effect at next restart
	bool			reverted;
	std::string		message;
};

/*!	Makes \a driver the chosen driver of the device at \a location
	("0000:00:1e.0"), live if its current driver can stop, else (with
	\a atBoot) at the next restart. A live switch is verified within
	\a timeout seconds: the new driver must hold the device; otherwise the
	previous policy and driver come back.
*/
status_t		UseDriver(const char* location, const char* driver,
					bool atBoot, int32 timeout, SwitchResult& result);

/*!	Disables the device at \a location: no driver runs it. Live if its
	driver can stop, else at the next restart.
*/
status_t		DisableDevice(const char* location, SwitchResult& result);

/*!	Removes the device's entry (Default). Takes effect at the next restart,
	or when the device's class is probed again.
*/
status_t		ResetDevice(const char* location, SwitchResult& result);

status_t		SetCopy(const char* driver, const char* copy,
					SwitchResult& result);

/*!	driver_policy_settle: once per start (drivers settle, a launch_daemon
	job). Verifies a switch made "at next restart", makes a switch the
	kernel undid at boot permanent, and removes entries whose chosen driver
	is not installed. \a summary gets one line per action.
*/
status_t		Settle(std::string& summary);


}	// namespace DriverChoice


#endif	// _DRIVER_CHOICE_H

/*
 * Copyright 2008-2011, Michael Lotz <mmlr@mlotz.ch>
 * Distributed under the terms of the MIT license.
 */
#ifndef USB_HID_DEVICE_H
#define USB_HID_DEVICE_H


#include "HIDParser.h"

#include <USB3.h>


class ProtocolHandler;
class HidrawProtocolHandler;


class HIDDevice {
public:
			const char*			HidrawReason() const { return fHidrawReason; }
			bool				HasHidraw() const { return fHidraw != NULL; }
								HIDDevice(usb_device device,
									const usb_configuration_info *config,
									size_t interfaceIndex, int32 quirkyIndex);
								~HIDDevice();

			void				SetParentCookie(int32 cookie);
			int32				ParentCookie() const { return fParentCookie; }

			status_t			InitCheck() const { return fStatus; }

			bool				IsOpen() const { return fOpenCount > 0; }
			status_t			Open(ProtocolHandler *handler, uint32 flags);
			status_t			Close(ProtocolHandler *handler);
			int32				OpenCount() const { return fOpenCount; }

			void				Removed();
			bool				IsRemoved() const { return fRemoved; }

			status_t			MaybeScheduleTransfer(HIDReport*);

			status_t			SendReport(HIDReport *report);

			HIDParser &			Parser() { return fParser; }

			// Renga (F-42)
			usb_device			USBDevice() const { return fDevice; }
			bool				HasOutputPipe() const
									{ return fOutputPipe != 0; }
			status_t			SendRawOutput(const uint8 *data,
									size_t length);
			size_t				InterfaceIndex() const
									{ return fInterfaceIndex; }
			ProtocolHandler *	ProtocolHandlerAt(uint32 index) const;

			// only to be used for the kernel debugger information
			usb_pipe			InterruptPipe() const { return fInterruptPipe; }

private:
	static	void				_TransferCallback(void *cookie,
									status_t status, void *data,
									size_t actualLength);
	static	void				_UnstallCallback(void *cookie,
									status_t status, void *data,
									size_t actualLength);

private:
			status_t			fStatus;
			usb_device			fDevice;
			usb_pipe			fInterruptPipe;
			size_t				fInterfaceIndex;
			uint8				fEndpointAddress;

			int32				fTransferScheduled;
			bigtime_t			fRetryDelay;
			bigtime_t			fFirstError;
			bool				fResetSent;
			size_t				fTransferBufferSize;
			uint8 *				fTransferBuffer;

			int32				fParentCookie;
			int32				fOpenCount;
			bool				fRemoved;

			HIDParser			fParser;


			uint32				fProtocolHandlerCount;
			ProtocolHandler *	fProtocolHandlerList;

			// Renga (F-42): raw access for game controllers
			usb_pipe			fOutputPipe;
			HidrawProtocolHandler *fHidraw;
			const char*			fHidrawReason;
				// batch 14: why the interface has a hidraw node or not (syslog)
			sem_id				fOutputDone;
			status_t			fOutputStatus;
	static	void				_OutputCallback(void *cookie,
									status_t status, void *data,
									size_t actualLength);
};


#endif // USB_HID_DEVICE_H

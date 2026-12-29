/*
 This file is part of Darling.

 Copyright (C) 2026 Darling Developers

 Darling is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 Darling is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with Darling.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef IOKITD_IOUSBHOSTDEVICE_H
#define IOKITD_IOUSBHOSTDEVICE_H

#include "IOUserClient.h"
#include "HostUSB.h"
#include <string>

// A USB device of the host (HostUSB.h), published as an IOUSBHostDevice in
// the service plane with an IOUSBHostInterface child for each interface of
// its active configuration. The properties are the ones IOUSBHostFamily
// documents for matching and for clients (IOKit/usb/IOUSBHostFamilyDefinitions.h,
// IOKit/usb/USB.h). Both services also answer to the class names of the
// IOUSBFamily of macOS 10.14 and older (IOUSBDevice, IOUSBInterface), which
// code built for those systems matches on.
//
// The services carry no I/O path of their own: the IOUSBLib plug-in that
// IOCreatePlugInInterfaceForService() loads for them (IOCFPlugInTypes) finds
// the host device from locationID (the bus number is its top byte) and
// "USB Address", and talks to it through usbfs in the client's process. What
// must be shared between processes, the exclusive open of a device, goes
// through the device's user client (IOUSBDeviceUserClient below).
class IOUSBHostDevice : public IOService
{
public:
	// Takes over device->descriptors
	explicit IOUSBHostDevice(HostUSBDevice* device);
	~IOUSBHostDevice();

	const char* className() const override;
	bool conformsTo(const char* className) override;
	NSDictionary* matchingDictionary() override;
	NSDictionary* getProperties() override;
	IOReturn newUserClient(uint32_t type, IOUserClient** client) override;

	const HostUSBDevice& host() const { return m_device; }

	// Exclusive open (USBDeviceOpen). Fails with kIOReturnExclusiveAccess
	// while another client has the device open.
	IOReturn open(IOUserClient* client);
	void close(IOUserClient* client);
	// The device is gone: clients that still hold the service get no user client
	void terminate() { m_terminated = true; }
	IOUserClient* owner() const { return m_owner; }

	// The host changed the active configuration (SetConfiguration)
	void setActiveConfiguration(int value);

	// Publishes the interfaces of the active configuration as children
	void publishInterfaces();
	void unpublishInterfaces();
	int publishedConfiguration() const { return m_publishedConfiguration; }

private:
	HostUSBDevice m_device;
	NSDictionary* m_properties;
	IOUserClient* m_owner = nullptr;
	bool m_terminated = false;
	int m_publishedConfiguration = 0;
	std::vector<IOService*> m_interfaces;
};

class IOUSBHostInterface : public IOService
{
public:
	IOUSBHostInterface(IOUSBHostDevice* device, int configuration, const HostUSBInterface& interface);
	~IOUSBHostInterface();

	const char* className() const override;
	bool conformsTo(const char* className) override;
	NSDictionary* matchingDictionary() override;
	NSDictionary* getProperties() override;

private:
	NSDictionary* m_properties;
};

// The connection type the plug-in opens the device's user client with
enum {
	kIOUSBDeviceUserClientConnectType = 0,
};

// Selectors of the device's user client (the plug-in's contract with
// iokitd; all are Darling's own). None takes arguments.
enum {
	kIOUSBDeviceUserClientOpen,
	kIOUSBDeviceUserClientClose,
	// The plug-in changed the configuration: publish the new interfaces
	// now rather than at the next look at sysfs
	kIOUSBDeviceUserClientRescan,
	// The plug-in reset the device for USBDeviceReEnumerate: publish it
	// again as a new attachment (a new sessionID), as a re-enumerated device is
	kIOUSBDeviceUserClientReEnumerate,
	kIOUSBDeviceUserClientSelectorCount,
};

class IOUSBDeviceUserClient : public IOUserClient
{
public:
	explicit IOUSBDeviceUserClient(IOUSBHostDevice* device);
	~IOUSBDeviceUserClient();

	const char* className() const override;
	NSDictionary* matchingDictionary() override;
	IOExternalMethod* getExternalMethodForIndex(UInt32 index) override;
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments* arguments) override;

private:
	IOUSBHostDevice* m_device;
};

#endif

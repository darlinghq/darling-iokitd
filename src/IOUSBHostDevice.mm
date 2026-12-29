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

#include "IOUSBHostDevice.h"
#include "HostUSBMonitor.h"
#include "ServiceRegistry.h"
#include <IOKit/IOKitKeys.h>
#import <Foundation/NSDictionary.h>
#import <Foundation/NSString.h>
#import <Foundation/NSValue.h>
#include <atomic>
#include <bitset>
#include <cstdio>
#include <cstring>
#include <time.h>

static NSString* const kKeyPlugInTypes = @"IOCFPlugInTypes";

// The plug-in types of IOUSBLib (kIOUSBDeviceUserClientTypeID,
// kIOUSBInterfaceUserClientTypeID in IOKit/usb/IOUSBLib.h) and the path of
// the plug-in relative to the extensions folder
static NSString* const kDeviceUserClientTypeID = @"9DC7B780-9EC0-11D4-A54F-000A27052861";
static NSString* const kInterfaceUserClientTypeID = @"2D9786C6-9EF3-11D4-AD51-000A27052861";
static NSString* const kUSBLibPlugIn = @"IOUSBHostFamily.kext/Contents/PlugIns/IOUSBLib.bundle";

static NSString* stringOrNil(const char* s)
{
	return s[0] ? [NSString stringWithUTF8String: s] : nil;
}

// sessionID tells two attachments of a device at the same location apart
// (a client that sees the same locationID with a new sessionID knows the
// device was re-enumerated). Any value that only grows will do.
static uint64_t newSessionID()
{
	static std::atomic<uint64_t> last{ 0 };
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	uint64_t now = uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
	uint64_t previous = last.load();
	uint64_t next;
	do
		next = now > previous ? now : previous + 1;
	while (!last.compare_exchange_weak(previous, next));
	return next;
}

static NSDictionary* devicePropertiesOf(const HostUSBDevice& d)
{
	NSMutableDictionary* props = [NSMutableDictionary dictionary];

	props[kKeyPlugInTypes] = @{ kDeviceUserClientTypeID: kUSBLibPlugIn };
	props[@"idVendor"] = @(d.idVendor);
	props[@"idProduct"] = @(d.idProduct);
	props[@"bcdDevice"] = @(d.bcdDevice);
	props[@"bcdUSB"] = @(d.bcdUSB);
	props[@"bDeviceClass"] = @(d.bDeviceClass);
	props[@"bDeviceSubClass"] = @(d.bDeviceSubClass);
	props[@"bDeviceProtocol"] = @(d.bDeviceProtocol);
	props[@"bMaxPacketSize0"] = @(d.bMaxPacketSize0);
	props[@"bNumConfigurations"] = @(d.bNumConfigurations);
	props[@"iManufacturer"] = @(d.iManufacturer);
	props[@"iProduct"] = @(d.iProduct);
	props[@"iSerialNumber"] = @(d.iSerialNumber);
	props[@"locationID"] = @(d.locationID);
	props[@"sessionID"] = @(newSessionID());
	// The device's address, under the current name and the one of the
	// IOUSBFamily of macOS 10.14 and older; likewise the speed and strings
	props[@"kUSBAddress"] = @(d.devnum);
	props[@"USB Address"] = @(d.devnum);
	props[@"Device Speed"] = @(d.speed);
	props[@"kUSBCurrentConfiguration"] = @(d.activeConfiguration);

	NSString* vendor = stringOrNil(d.manufacturer);
	NSString* product = stringOrNil(d.product);
	NSString* serial = stringOrNil(d.serial);
	if (vendor)
	{
		props[@"kUSBVendorString"] = vendor;
		props[@"USB Vendor Name"] = vendor;
	}
	if (product)
	{
		props[@"kUSBProductString"] = product;
		props[@"USB Product Name"] = product;
	}
	if (serial)
	{
		props[@"kUSBSerialNumberString"] = serial;
		props[@"USB Serial Number"] = serial;
	}
	return props;
}

IOUSBHostDevice::IOUSBHostDevice(HostUSBDevice* device)
: m_device(*device), m_properties([devicePropertiesOf(*device) retain])
{
	device->descriptors = nullptr;
	device->descriptorsLength = 0;
}

IOUSBHostDevice::~IOUSBHostDevice()
{
	unpublishInterfaces();
	HostUSBClearDevice(&m_device);
	[m_properties release];
}

const char* IOUSBHostDevice::className() const
{
	return "IOUSBHostDevice";
}

bool IOUSBHostDevice::conformsTo(const char* name)
{
	return std::strcmp(name, "IOUSBHostDevice") == 0 || std::strcmp(name, "IOUSBDevice") == 0
		|| IOService::conformsTo(name);
}

NSDictionary* IOUSBHostDevice::matchingDictionary()
{
	NSMutableDictionary* dict = [NSMutableDictionary dictionaryWithDictionary: m_properties];
	dict[@"IOClass"] = @"IOUSBHostDevice";
	return dict;
}

NSDictionary* IOUSBHostDevice::getProperties()
{
	return m_properties;
}

IOReturn IOUSBHostDevice::newUserClient(uint32_t type, IOUserClient** client)
{
	if (type != kIOUSBDeviceUserClientConnectType)
	{
		*client = nullptr;
		return kIOReturnUnsupported;
	}
	// The user client keeps a reference to the device, which cannot be taken
	// once iokitd has dropped its own
	if (m_terminated)
	{
		*client = nullptr;
		return kIOReturnNoDevice;
	}
	*client = new IOUSBDeviceUserClient(this);
	return kIOReturnSuccess;
}

IOReturn IOUSBHostDevice::open(IOUserClient* client)
{
	if (m_owner && m_owner != client)
		return kIOReturnExclusiveAccess;
	m_owner = client;
	return kIOReturnSuccess;
}

void IOUSBHostDevice::close(IOUserClient* client)
{
	if (m_owner == client)
		m_owner = nullptr;
}

void IOUSBHostDevice::setActiveConfiguration(int value)
{
	m_device.activeConfiguration = value;
	NSMutableDictionary* props = [m_properties mutableCopy];
	props[@"kUSBCurrentConfiguration"] = @(value);
	[m_properties release];
	m_properties = props;
}

void IOUSBHostDevice::publishInterfaces()
{
	unpublishInterfaces();
	m_publishedConfiguration = m_device.activeConfiguration;

	size_t length;
	const uint8_t* configuration = HostUSBConfigurationByValue(&m_device, m_device.activeConfiguration, &length);
	if (!configuration)
		return;

	int count;
	HostUSBInterface* interfaces = HostUSBCopyInterfaces(configuration, length, &count);
	// A faulty device can describe an interface twice; there is one service per number
	std::bitset<256> published;
	for (int i = 0; i < count; i++)
	{
		// One service per interface, for its first alternate setting as macOS does
		if (interfaces[i].bAlternateSetting != 0 || published[interfaces[i].bInterfaceNumber])
			continue;
		published[interfaces[i].bInterfaceNumber] = true;
		IOUSBHostInterface* service = new IOUSBHostInterface(this, m_device.activeConfiguration, interfaces[i]);
		char name[32];
		snprintf(name, sizeof(name), "IOUSBHostInterface@%u", interfaces[i].bInterfaceNumber);
		service->registerInPlane(kIOServicePlane, name, this);
		ServiceRegistry::instance()->registerService(service);
		m_interfaces.push_back(service);
	}
	free(interfaces);
}

void IOUSBHostDevice::unpublishInterfaces()
{
	for (IOService* service : m_interfaces)
	{
		// First, so that its termination still matches on its parent
		ServiceRegistry::instance()->unregisterService(service);
		service->detachFromPlane(kIOServicePlane);
		service->releaseLater();
	}
	m_interfaces.clear();
}

// --- interfaces ------------------------------------------------------------

static NSDictionary* interfacePropertiesOf(const HostUSBDevice& d, int configuration, const HostUSBInterface& i)
{
	NSMutableDictionary* props = [NSMutableDictionary dictionary];

	props[kKeyPlugInTypes] = @{ kInterfaceUserClientTypeID: kUSBLibPlugIn };
	props[@"bInterfaceNumber"] = @(i.bInterfaceNumber);
	props[@"bAlternateSetting"] = @(i.bAlternateSetting);
	props[@"bInterfaceClass"] = @(i.bInterfaceClass);
	props[@"bInterfaceSubClass"] = @(i.bInterfaceSubClass);
	props[@"bInterfaceProtocol"] = @(i.bInterfaceProtocol);
	props[@"bNumEndpoints"] = @(i.bNumEndpoints);
	props[@"iInterface"] = @(i.iInterface);
	props[@"bConfigurationValue"] = @(configuration);
	props[@"idVendor"] = @(d.idVendor);
	props[@"idProduct"] = @(d.idProduct);
	props[@"bcdDevice"] = @(d.bcdDevice);
	props[@"locationID"] = @(d.locationID);
	return props;
}

IOUSBHostInterface::IOUSBHostInterface(IOUSBHostDevice* device, int configuration, const HostUSBInterface& interface)
: m_properties([interfacePropertiesOf(device->host(), configuration, interface) retain])
{
}

IOUSBHostInterface::~IOUSBHostInterface()
{
	[m_properties release];
}

const char* IOUSBHostInterface::className() const
{
	return "IOUSBHostInterface";
}

bool IOUSBHostInterface::conformsTo(const char* name)
{
	return std::strcmp(name, "IOUSBHostInterface") == 0 || std::strcmp(name, "IOUSBInterface") == 0
		|| IOService::conformsTo(name);
}

NSDictionary* IOUSBHostInterface::matchingDictionary()
{
	NSMutableDictionary* dict = [NSMutableDictionary dictionaryWithDictionary: m_properties];
	dict[@"IOClass"] = @"IOUSBHostInterface";
	return dict;
}

NSDictionary* IOUSBHostInterface::getProperties()
{
	return m_properties;
}

// --- the device's user client ----------------------------------------------

IOUSBDeviceUserClient::IOUSBDeviceUserClient(IOUSBHostDevice* device)
: m_device(device)
{
	m_device->retain();
}

IOUSBDeviceUserClient::~IOUSBDeviceUserClient()
{
	// A client that goes away (or crashes) gives up its open
	m_device->close(this);
	m_device->release();
}

const char* IOUSBDeviceUserClient::className() const
{
	return "IOUSBDeviceUserClient";
}

NSDictionary* IOUSBDeviceUserClient::matchingDictionary()
{
	return @{};
}

IOExternalMethod* IOUSBDeviceUserClient::getExternalMethodForIndex(UInt32 index)
{
	// Everything goes through externalMethod()
	return nullptr;
}

IOReturn IOUSBDeviceUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments* arguments)
{
	switch (selector)
	{
		case kIOUSBDeviceUserClientOpen:
			return m_device->open(this);
		case kIOUSBDeviceUserClientClose:
			m_device->close(this);
			return kIOReturnSuccess;
		case kIOUSBDeviceUserClientRescan:
		case kIOUSBDeviceUserClientReEnumerate:
			// Only the client that has the device open changes it
			if (m_device->owner() != this)
				return kIOReturnNotOpen;
			if (selector == kIOUSBDeviceUserClientRescan)
				HostUSBMonitor::rescan();
			else
				HostUSBMonitor::reEnumerate(m_device);
			return kIOReturnSuccess;
		default:
			return kIOReturnBadArgument;
	}
}

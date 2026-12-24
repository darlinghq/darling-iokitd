/*
 This file is part of Darling.

 Copyright (C) 2026 Lubos Dolezel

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

#include "IOPCIDevice.h"
#include <CoreFoundation/CFPreferences.h>
#import <Foundation/NSString.h>
#import <Foundation/NSData.h>
#import <Foundation/NSDictionary.h>
#include <cstdio>
#include <cstring>

// 4 little-endian bytes, the form of the numbers in a PCI device's properties
static NSData* number(uint32_t value)
{
	uint8_t bytes[4] = { uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24) };
	return [NSData dataWithBytes: bytes length: sizeof(bytes)];
}

static NSData* string(const char* value)
{
	return [NSData dataWithBytes: value length: strlen(value) + 1];
}

// The PCI binding's "compatible" list, NUL-terminated strings one after another: the subsystem ids if
// they say more than the device's own, the device's ids and the class
static NSData* compatible(const host_gpu& gpu)
{
	NSMutableData* data = [NSMutableData data];
	char text[32];

	if (gpu.subsystem_vendor_id != 0 &&
		(gpu.subsystem_vendor_id != gpu.vendor_id || gpu.subsystem_id != gpu.device_id))
	{
		snprintf(text, sizeof(text), "pci%x,%x", gpu.subsystem_vendor_id, gpu.subsystem_id);
		[data appendData: string(text)];
	}
	snprintf(text, sizeof(text), "pci%x,%x", gpu.vendor_id, gpu.device_id);
	[data appendData: string(text)];
	snprintf(text, sizeof(text), "pciclass,%06x", gpu.class_code);
	[data appendData: string(text)];
	return data;
}

IOPCIDevice::IOPCIDevice(const host_gpu& gpu, const char* model, bool primary)
	: m_card(gpu.card), m_primary(primary)
{
	char debug[32];
	snprintf(debug, sizeof(debug), "%u:%u:%u", gpu.bus, gpu.device, gpu.function);

	NSMutableDictionary* properties = [NSMutableDictionary dictionary];
	properties[@"class-code"] = number(gpu.class_code);
	properties[@"vendor-id"] = number(gpu.vendor_id);
	properties[@"device-id"] = number(gpu.device_id);
	properties[@"subsystem-vendor-id"] = number(gpu.subsystem_vendor_id);
	properties[@"subsystem-id"] = number(gpu.subsystem_id);
	properties[@"revision-id"] = number(gpu.revision_id);
	properties[@"name"] = string("display");
	properties[@"IOName"] = @"display";
	properties[@"compatible"] = compatible(gpu);
	properties[@"pcidebug"] = [NSString stringWithUTF8String: debug];
	if (model)
		properties[@"model"] = string(model);

	m_properties = [properties copy];
}

const char* IOPCIDevice::className() const
{
	return "IOPCIDevice";
}

NSDictionary* IOPCIDevice::matchingDictionary()
{
	return @{
		@"IOProviderClass": @"IOPCIDevice",
		@"IOClass": @"IOPCIDevice",
	};
}

NSDictionary* IOPCIDevice::getProperties()
{
	if (!m_primary)
		return m_properties;

	// read on each request, so that a changed setting applies without restarting iokitd
	CFPreferencesSynchronize(CFSTR("org.darlinghq.platform"), kCFPreferencesAnyUser, kCFPreferencesCurrentHost);
	CFPropertyListRef name = CFPreferencesCopyValue(CFSTR("GPUName"), CFSTR("org.darlinghq.platform"),
		kCFPreferencesAnyUser, kCFPreferencesCurrentHost);
	NSDictionary* result = m_properties;

	if (name && CFGetTypeID(name) == CFStringGetTypeID() && CFStringGetLength((CFStringRef) name) > 0)
	{
		NSMutableDictionary* properties = [[m_properties mutableCopy] autorelease];
		properties[@"model"] = string([(NSString*) name UTF8String]);
		result = properties;
	}
	if (name)
		CFRelease(name);
	return result;
}

IOPCIDevice* IOPCIDevice::forCard(const std::string& card)
{
	for (IOObject* object : ServiceRegistry::instance()->matchingServices(@{ @"IOClass": @"IOPCIDevice" }))
	{
		IOPCIDevice* pci = dynamic_cast<IOPCIDevice*>(object);
		if (pci && pci->m_card == card)
			return pci;
	}
	return nullptr;
}

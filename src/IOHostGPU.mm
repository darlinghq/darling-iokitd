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

#include "IOHostGPU.h"
#include <IOKit/IOKitKeys.h>
#include <CoreFoundation/CFNumber.h>
#import <Foundation/NSString.h>
#import <Foundation/NSData.h>
#import <Foundation/NSNumber.h>
#include <sys/sysctl.h>
#include <dirent.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// The first line of a sysfs file, or an empty string
static std::string readSysfs(const std::string& path)
{
	FILE* file = fopen(path.c_str(), "r");
	if (!file)
		return std::string();

	char line[128];
	std::string result;
	if (fgets(line, sizeof(line), file))
	{
		result = line;
		while (!result.empty() && (result.back() == '\n' || result.back() == '\r'))
			result.pop_back();
	}
	fclose(file);
	return result;
}

// A PCI id as the 4 little-endian bytes that IOPCIDevice's "vendor-id" and "device-id" are
static NSData* pciID(uint32_t value)
{
	uint8_t bytes[4] = { uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24) };
	return [NSData dataWithBytes: bytes length: sizeof(bytes)];
}

// "cardN" and nothing else: the connectors of a device are "cardN-<connector>" in the same directory
static bool isCardName(const char* name)
{
	if (strncmp(name, "card", 4) != 0 || name[4] == '\0')
		return false;
	for (const char* c = name + 4; *c; c++)
	{
		if (*c < '0' || *c > '9')
			return false;
	}
	return true;
}

static uint64_t systemMemoryShare()
{
	uint64_t memsize = 0;
	size_t length = sizeof(memsize);
	if (sysctlbyname("hw.memsize", &memsize, &length, NULL, 0) != 0)
		return 0;
	return memsize / 2;
}

IOHostGPU::IOHostGPU(NSDictionary* properties)
{
	m_properties = [properties retain];
}

NSDictionary* IOHostGPU::getProperties()
{
	return m_properties;
}

void IOHostGPU::registerSelf(ServiceRegistry* targetServiceRegistry, const char* sysfs_drm_directory)
{
	DIR* directory = opendir(sysfs_drm_directory);
	if (!directory)
		return;

	std::vector<std::string> cards;
	while (struct dirent* entry = readdir(directory))
	{
		if (isCardName(entry->d_name))
			cards.push_back(entry->d_name);
	}
	closedir(directory);

	for (const std::string& card : cards)
	{
		std::string device = std::string(sysfs_drm_directory) + "/" + card + "/device/";
		std::string vendor = readSysfs(device + "vendor");
		std::string deviceID = readSysfs(device + "device");
		std::string vram = readSysfs(device + "mem_info_vram_total");

		// the memory of the GPU itself if the driver tells, otherwise a share of system memory
		// (our policy, see the header)
		uint64_t bytes = vram.empty() ? 0 : strtoull(vram.c_str(), nullptr, 10);
		if (bytes == 0)
			bytes = systemMemoryShare();

		NSMutableDictionary* accelerator = [NSMutableDictionary dictionary];
		accelerator[@"IOMatchCategory"] = @"IOAccelerator";
		if (!vendor.empty())
			accelerator[@"vendor-id"] = pciID((uint32_t) strtoul(vendor.c_str(), nullptr, 16));
		if (!deviceID.empty())
			accelerator[@"device-id"] = pciID((uint32_t) strtoul(deviceID.c_str(), nullptr, 16));

		if (bytes != 0)
			accelerator[@"VRAM,totalMB"] = @(bytes / (1024 * 1024));

		IOAccelerator* acc = new IOAccelerator(accelerator);
		targetServiceRegistry->registerService(acc);
		acc->registerInPlane(kIOServicePlane, "IOAccelerator", IORegistryEntry::root());
	}
}

const char* IOAccelerator::className() const
{
	return "IOAccelerator";
}

NSDictionary* IOAccelerator::matchingDictionary()
{
	return @{
		@"IOProviderClass": @"IOAccelerator",
		@"IOClass": @"IOAccelerator",
	};
}

void IOAccelerator::setVulkanIdentity(NSData* vendorID, NSData* deviceID)
{
	NSMutableDictionary* properties = [m_properties mutableCopy];
	properties[@"vendor-id"] = vendorID;
	properties[@"device-id"] = deviceID;
	[m_properties release];
	m_properties = properties;
	m_claimedByVulkan = true;
}

const char* DarlingGPURegistry::className() const
{
	return "DarlingGPURegistry";
}

NSDictionary* DarlingGPURegistry::matchingDictionary()
{
	return @{
		@"IOProviderClass": @"DarlingGPURegistry",
		@"IOClass": @"DarlingGPURegistry",
	};
}

void DarlingGPURegistry::registerSelf(ServiceRegistry* targetServiceRegistry)
{
	DarlingGPURegistry* registry = new DarlingGPURegistry;
	targetServiceRegistry->registerService(registry);
	registry->registerInPlane(kIOServicePlane, "DarlingGPURegistry", IORegistryEntry::root());
}

// Whether the property holds exactly the 4 bytes of 'wanted', or is not there
static bool absentOrEqual(NSDictionary* properties, NSString* key, NSData* wanted)
{
	NSData* have = properties[key];
	return have == nil || [have isEqualToData: wanted];
}

// The first host GPU that Metal has not claimed and whose ids do not contradict the given ones: with 'strict' one that
// has both (so they are equal), otherwise one that lacks at least one
static IOAccelerator* unclaimedAccelerator(NSData* vendorID, NSData* deviceID, bool strict)
{
	for (IOObject* object : ServiceRegistry::instance()->matchingServices(@{ @"IOClass": @"IOAccelerator" }))
	{
		IOAccelerator* accelerator = dynamic_cast<IOAccelerator*>(object);
		if (!accelerator)
			continue;
		NSDictionary* properties = accelerator->getProperties();

		if (accelerator->claimedByVulkan() ||
			!absentOrEqual(properties, @"vendor-id", vendorID) ||
			!absentOrEqual(properties, @"device-id", deviceID))
			continue;

		bool hasIDs = properties[@"vendor-id"] != nil && properties[@"device-id"] != nil;
		if (hasIDs == strict)
			return accelerator;
	}
	return nullptr;
}

IOReturn DarlingGPURegistry::setProperties(NSDictionary* properties)
{
	NSNumber* number = properties[@kIORegistryEntryIDKey];
	NSData* vendorID = properties[@"vendor-id"];
	NSData* deviceID = properties[@"device-id"];
	int64_t value;

	if (number == nil || CFGetTypeID((CFTypeRef) number) != CFNumberGetTypeID() ||
		!CFNumberGetValue((CFNumberRef) number, kCFNumberSInt64Type, &value) ||
		![vendorID isKindOfClass: [NSData class]] || [vendorID length] != 4 ||
		![deviceID isKindOfClass: [NSData class]] || [deviceID length] != 4)
		return kIOReturnBadArgument;

	uint64_t registryID = value;
	if (registryID == 0)
		return kIOReturnBadArgument;

	IORegistryEntry* existing = IORegistryEntry::findById(registryID);
	if (existing)
	{
		IOAccelerator* existingAccel = dynamic_cast<IOAccelerator*>(existing);
		if (!existingAccel)
		{
			existing->release();
			return kIOReturnBadArgument;
		}
		NSDictionary* existingProps = existingAccel->getProperties();
		bool idsMatch = absentOrEqual(existingProps, @"vendor-id", vendorID) &&
			absentOrEqual(existingProps, @"device-id", deviceID);
		if (existingAccel->claimedByVulkan())
		{
			existing->release();
			return idsMatch ? kIOReturnSuccess : kIOReturnBadArgument;
		}
		if (!idsMatch)
		{
			existing->release();
			return kIOReturnBadArgument;
		}
		existingAccel->setVulkanIdentity(vendorID, deviceID);
		existing->release();
		return kIOReturnSuccess;
	}

	IOAccelerator* accelerator = unclaimedAccelerator(vendorID, deviceID, true);
	if (!accelerator)
		accelerator = unclaimedAccelerator(vendorID, deviceID, false);

	bool created = false;
	if (!accelerator)
	{
		accelerator = new IOAccelerator(@{ @"IOMatchCategory": @"IOAccelerator" });
		created = true;
	}

	accelerator->changeID(registryID);
	accelerator->setVulkanIdentity(vendorID, deviceID);
	if (created)
	{
		accelerator->registerInPlane(kIOServicePlane, "IOAccelerator", IORegistryEntry::root());
		ServiceRegistry::instance()->registerService(accelerator);
	}
	return kIOReturnSuccess;
}

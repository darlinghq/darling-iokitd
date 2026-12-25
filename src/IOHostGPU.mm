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
#include "IOPCIDevice.h"
#include "HostGPU.h"
#include "HostNVML.h"
#include <elfcalls.h>
#include <IOKit/IOKitKeys.h>
#include <CoreFoundation/CFNumber.h>
#import <Foundation/NSString.h>
#import <Foundation/NSData.h>
#import <Foundation/NSNumber.h>
#include <sys/sysctl.h>
#include <string.h>
#include <unistd.h>

static const size_t kMaxGPUs = 16;

extern "C" struct elf_calls* _elfcalls;

static void* openHostLibrary(const char* name)
{
	return _elfcalls->dlopen(name);
}

static void* findHostSymbol(void* library, const char* symbol)
{
	return _elfcalls->dlsym(library, symbol);
}

// The video memory of the GPU as its driver tells it, 0 if it does not
static uint64_t driverVideoMemory(const host_gpu& gpu)
{
	if (gpu.vram_bytes != 0 || !gpu.is_pci || strcmp(gpu.driver, "nvidia") != 0 ||
		!_elfcalls || !_elfcalls->dlopen || !_elfcalls->dlsym)
		return gpu.vram_bytes;
	return host_nvml_vram(openHostLibrary, findHostSymbol, &gpu);
}

// A PCI id as the 4 little-endian bytes that IOPCIDevice's "vendor-id" and "device-id" are
static NSData* pciID(uint32_t value)
{
	uint8_t bytes[4] = { uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24) };
	return [NSData dataWithBytes: bytes length: sizeof(bytes)];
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

void IOHostGPU::registerSelf(ServiceRegistry* targetServiceRegistry, const char* sysfs_drm_directory,
	const char* pci_ids_paths[])
{
	const char* pciIDs = nullptr;
	for (size_t i = 0; pci_ids_paths[i] && !pciIDs; i++)
	{
		if (access(pci_ids_paths[i], R_OK) == 0)
			pciIDs = pci_ids_paths[i];
	}

	host_gpu gpus[kMaxGPUs];
	size_t count = host_gpus(sysfs_drm_directory, gpus, kMaxGPUs);
	bool primary = true;

	for (size_t i = 0; i < count; i++)
	{
		const host_gpu& gpu = gpus[i];
		char name[320];
		const char* model = host_gpu_name(&gpu, pciIDs, name, sizeof(name)) ? name : nullptr;

		IORegistryEntry* parent = IORegistryEntry::root();
		if (gpu.is_pci)
		{
			IOPCIDevice* pci = new IOPCIDevice(gpu, model, primary);
			primary = false;
			targetServiceRegistry->registerService(pci);
			pci->registerInPlane(kIOServicePlane, "display", parent);
			parent = pci;
		}

		// the memory of the GPU itself if the driver tells, otherwise a share of system memory
		// (our policy, see the header)
		uint64_t bytes = driverVideoMemory(gpu);
		if (bytes == 0)
			bytes = systemMemoryShare();

		NSMutableDictionary* accelerator = [NSMutableDictionary dictionary];
		accelerator[@"IOClass"] = @"IOAccelerator";
		accelerator[@"IOMatchCategory"] = @"IOAccelerator";
		if (gpu.has_ids)
		{
			accelerator[@"vendor-id"] = pciID(gpu.vendor_id);
			accelerator[@"device-id"] = pciID(gpu.device_id);
		}
		if (bytes != 0)
			accelerator[@"VRAM,totalMB"] = @(bytes / (1024 * 1024));

		IOAccelerator* acc = new IOAccelerator(accelerator);
		targetServiceRegistry->registerService(acc);
		acc->registerInPlane(kIOServicePlane, "IOAccelerator", parent);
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
		accelerator = new IOAccelerator(@{ @"IOClass": @"IOAccelerator", @"IOMatchCategory": @"IOAccelerator" });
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

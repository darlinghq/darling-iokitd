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

#ifndef IOKITD_IOHOSTGPU_H
#define IOKITD_IOHOSTGPU_H

#include "IOService.h"
#include "ServiceRegistry.h"

// The GPUs of the host, as the service applications (and OpenGL.framework) look for to find
// out how much graphics memory there is: IOServiceMatching("IOAccelerator"), one per DRM device
// the host has. It carries the PCI vendor-id and device-id and "VRAM,totalMB" (megabytes), the
// memory the GPU has of its own, which the DRM driver tells in sysfs (amdgpu does) or which NVIDIA's
// NVML library tells for its proprietary driver.
//
// Policy of Darling (not of macOS): for a GPU whose driver tells nothing (integrated and virtual
// GPUs, which use system memory, and the nouveau, i915 and xe drivers, which have no sysfs file for
// it) the figure is half of the system memory, so that applications
// that size their graphics budget from it do not assume a tiny GPU. This is the only place that
// decides it.
//
// A GPU that sysfs tells nothing about (the DRM device of a Qualcomm or Apple GPU is a platform device,
// which has no PCI ids) gets its ids, and the registry ID that Metal reports for it, from Metal through
// DarlingGPURegistry below.
//
// A GPU that is a PCI device also gets an IOPCIDevice (see IOPCIDevice.h), which the accelerator is a
// child of. No "IOGLBundleName", "MetalPluginName" or "PerformanceStatistics" are published: Darling has
// no driver bundles to name and no counters that every host driver offers.
//
// No IOFramebuffer is published: Apple silicon Macs have none, so applications handle its absence.
class IOHostGPU : public IOService
{
protected:
	IOHostGPU(NSDictionary* properties);
public:
	NSDictionary* getProperties() override;

	// Creates the services for the DRM devices found in sysfs_drm_directory, with names from the first
	// of the pci.ids files that can be read (the host's /sys and /usr are visible below
	// /Volumes/SystemRoot). pci_ids_paths ends with nullptr.
	static void registerSelf(ServiceRegistry* targetServiceRegistry, const char* sysfs_drm_directory,
		const char* pci_ids_paths[]);
protected:
	NSDictionary* m_properties;
};

class IOAccelerator : public IOHostGPU
{
public:
	IOAccelerator(NSDictionary* properties) : IOHostGPU(properties) {}
	const char* className() const override;
	NSDictionary* matchingDictionary() override;

	// The PCI ids Vulkan reports (4 byte CFData each) and whether Metal has claimed this service
	void setVulkanIdentity(NSData* vendorID, NSData* deviceID);
	bool claimedByVulkan() const { return m_claimedByVulkan; }
private:
	bool m_claimedByVulkan = false;
};

// How Metal tells iokitd about the GPUs Vulkan knows. IORegistryEntrySetCFProperties() on the one service of
// this class takes a dictionary with
//   IORegistryEntryID  the number -[MTLDevice registryID] answers
//   vendor-id          4 bytes, VkPhysicalDeviceProperties::vendorID, little-endian
//   device-id          4 bytes, VkPhysicalDeviceProperties::deviceID, little-endian
// and makes sure an IOAccelerator with that registry ID and those ids exists, so that
// IORegistryEntryIDMatching([device registryID]) finds it, as it does on macOS. A host GPU that sysfs
// published without ids, or with the same ids, becomes that IOAccelerator; otherwise one is added.
// Telling the same GPU again changes nothing.
class DarlingGPURegistry : public IOService
{
public:
	const char* className() const override;
	NSDictionary* matchingDictionary() override;
	IOReturn setProperties(NSDictionary* properties) override;

	static void registerSelf(ServiceRegistry* targetServiceRegistry);
};

#endif

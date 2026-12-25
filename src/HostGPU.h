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

#ifndef IOKITD_HOSTGPU_H
#define IOKITD_HOSTGPU_H

// What the host's sysfs and pci.ids tell about its GPUs. Plain C, so that it can be tested natively.

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct host_gpu
{
	char card[32];			// "cardN"
	char driver[64];		// the DRM driver, e.g. "amdgpu"; empty if unknown
	int has_ids;			// vendor_id and device_id are valid
	int is_pci;				// a PCI device of the display class; the fields below up to 'function' are valid
	uint32_t vendor_id, device_id;
	uint32_t subsystem_vendor_id, subsystem_id;
	uint32_t revision_id;
	uint32_t class_code;	// base class, subclass and programming interface, 24 bits
	unsigned domain, bus, device, function;
	int boot_vga;			// the GPU the firmware started the console on
	uint64_t vram_bytes;	// 0 if the driver does not tell
};

// Fills 'gpus' with the cards of the sysfs DRM class directory, the boot VGA device first and then
// in the order of their numbers, and returns how many there are (at most 'max').
size_t host_gpus(const char* sysfs_drm_directory, struct host_gpu* gpus, size_t max);

// A marketing-like name for the GPU, e.g. "NVIDIA GeForce RTX 3060", from the pci.ids file at
// 'pci_ids_path' (may be NULL or unreadable). Without an entry there the name is the vendor's (if
// known) and "GPU". Returns 0 if nothing at all is known about the GPU.
int host_gpu_name(const struct host_gpu* gpu, const char* pci_ids_path, char* name, size_t size);

#ifdef __cplusplus
}
#endif

#endif

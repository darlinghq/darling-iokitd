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

#include "HostNVML.h"
#include <stddef.h>
#include <stdio.h>

// The parts of the NVML API used, as NVIDIA documents them (nvml.h)
typedef struct nvml_device* nvml_device_t;
struct nvml_memory { unsigned long long total, free, used; };

uint64_t host_nvml_vram(host_dlopen_fn open_library, host_dlsym_fn find_symbol, const struct host_gpu* gpu)
{
	void* library = open_library("libnvidia-ml.so.1");
	if (!library)
		return 0;

	// NVML returns 0 (NVML_SUCCESS) on success
	int (*init)(void) = (int (*)(void)) find_symbol(library, "nvmlInit_v2");
	int (*shut_down)(void) = (int (*)(void)) find_symbol(library, "nvmlShutdown");
	int (*by_bus_id)(const char*, nvml_device_t*) =
		(int (*)(const char*, nvml_device_t*)) find_symbol(library, "nvmlDeviceGetHandleByPciBusId_v2");
	int (*memory_info)(nvml_device_t, struct nvml_memory*) =
		(int (*)(nvml_device_t, struct nvml_memory*)) find_symbol(library, "nvmlDeviceGetMemoryInfo");
	if (!init || !shut_down || !by_bus_id || !memory_info || init() != 0)
		return 0;

	char bus_id[32];
	snprintf(bus_id, sizeof(bus_id), "%08x:%02x:%02x.%x", gpu->domain, gpu->bus, gpu->device, gpu->function);

	uint64_t bytes = 0;
	nvml_device_t device = NULL;
	struct nvml_memory memory;
	if (by_bus_id(bus_id, &device) == 0 && memory_info(device, &memory) == 0)
		bytes = memory.total;

	shut_down();
	return bytes;
}

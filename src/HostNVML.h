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

#ifndef IOKITD_HOSTNVML_H
#define IOKITD_HOSTNVML_H

// The video memory of a GPU of NVIDIA's proprietary driver, which puts none of it in sysfs, from the
// driver's management library (NVML, libnvidia-ml.so.1). The library is loaded at run time and is
// not needed. Plain C, so that it can be tested natively.

#include "HostGPU.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void* (*host_dlopen_fn)(const char* name);
typedef void* (*host_dlsym_fn)(void* library, const char* symbol);

// Bytes of video memory of the PCI GPU, or 0 if NVML is missing or does not know the device
uint64_t host_nvml_vram(host_dlopen_fn open_library, host_dlsym_fn find_symbol, const struct host_gpu* gpu);

#ifdef __cplusplus
}
#endif

#endif

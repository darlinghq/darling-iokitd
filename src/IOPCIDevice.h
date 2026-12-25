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

#ifndef IOKITD_IOPCIDEVICE_H
#define IOKITD_IOPCIDEVICE_H

#include "IOService.h"
#include "ServiceRegistry.h"
#include "HostGPU.h"
#include <string>

// A GPU of the host that is a PCI device, as the IOPCIDevice of the display class a Mac has for it:
// IOServiceMatching("IOPCIDevice") with "class-code", "vendor-id", "device-id" and "model". The ids are
// 4 bytes of little-endian CFData and the strings NUL-terminated CFData, as the IORegistry of a Mac
// holds them. Its IOAccelerator and the displays connected to it are its children in the service
// plane, so that a recursive property search through the parents finds the GPU's properties.
//
// "model" is the host's pci.ids name of the GPU. The GPUName setting of the org.darlinghq.platform
// preferences domain (which Metal reports too) replaces it for the first GPU.
class IOPCIDevice : public IOService
{
public:
	IOPCIDevice(const host_gpu& gpu, const char* model, bool primary);

	const char* className() const override;
	NSDictionary* matchingDictionary() override;
	NSDictionary* getProperties() override;

	// The device behind a DRM card ("cardN"), or nullptr
	static IOPCIDevice* forCard(const std::string& card);
private:
	NSDictionary* m_properties;
	std::string m_card;
	bool m_primary;
};

#endif

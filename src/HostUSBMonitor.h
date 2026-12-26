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

#ifndef IOKITD_HOSTUSBMONITOR_H
#define IOKITD_HOSTUSBMONITOR_H

#include "ServiceRegistry.h"

class IOUSBHostDevice;

// Publishes the host's USB devices (HostUSB.h) as IOUSBHostDevice services.
// Like HostInputMonitor it looks at sysfs once a second (the Darwin guest has
// no inotify or uevent socket): a new device is published, a device that
// is gone is unpublished, and when a device's active configuration changes
// its interfaces are published again. A device that is re-enumerated at the
// same location gets a new address, so it is a new device with a new
// sessionID. Listing needs no permission; opening a device needs access to
// its usbfs node, which iokitd never asks for.
class HostUSBMonitor
{
public:
	static void start(ServiceRegistry* registry);
	// Looks at sysfs now
	static void rescan();
	// Unpublishes the device and publishes it again as a new attachment
	static void reEnumerate(IOUSBHostDevice* device);
};

#endif

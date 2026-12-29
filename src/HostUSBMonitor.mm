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

#include "HostUSBMonitor.h"
#include "IOUSBHostDevice.h"
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOKitLib.h>
#include <os/log.h>
#include <map>
#include <string>
#include <utility>

namespace {

// A device is the same device while it keeps its sysfs name and address
typedef std::pair<std::string, int> DeviceKey;

struct Monitor
{
	ServiceRegistry* registry;
	std::map<DeviceKey, IOUSBHostDevice*> devices;
	dispatch_source_t timer;

	void scan();
	void remove(std::map<DeviceKey, IOUSBHostDevice*>::iterator it);
};

Monitor* monitor;

// A registry entry name is an io_name_t and a component of the entry's path, and
// the product string of a device can be longer and hold any character
std::string entryName(const char* product)
{
	std::string name = product;
	if (name.size() >= sizeof(io_name_t))
	{
		size_t length = sizeof(io_name_t) - 1;
		// Not in the middle of a UTF-8 sequence
		while (length > 0 && (name[length] & 0xc0) == 0x80)
			length--;
		name.resize(length);
	}
	for (char& c : name)
		if (c == '/')
			c = '_';
	return name;
}

void Monitor::remove(std::map<DeviceKey, IOUSBHostDevice*>::iterator it)
{
	IOUSBHostDevice* device = it->second;
	os_log(OS_LOG_DEFAULT, "iokitd: USB device %{public}s removed", it->first.first.c_str());
	devices.erase(it);
	device->terminate();
	device->unpublishInterfaces();
	registry->unregisterService(device);
	device->detachFromPlane(kIOServicePlane);
	// Gone from the registry; clients that still hold it keep it alive
	device->releaseLater();
}

void Monitor::scan()
{
	HostUSBDevice* list;
	int count = HostUSBListDevices(&list);
	if (count < 0)
		count = 0;

	std::map<DeviceKey, int> present;
	for (int i = 0; i < count; i++)
		present[DeviceKey(list[i].sysname, list[i].devnum)] = i;

	for (auto it = devices.begin(); it != devices.end();)
	{
		auto current = it++;
		if (!present.count(current->first))
			remove(current);
	}

	for (const auto& [key, index] : present)
	{
		HostUSBDevice& d = list[index];
		auto known = devices.find(key);

		if (known != devices.end())
		{
			// SetConfiguration changes which interfaces exist
			IOUSBHostDevice* device = known->second;
			if (device->publishedConfiguration() != d.activeConfiguration)
			{
				device->setActiveConfiguration(d.activeConfiguration);
				device->publishInterfaces();
			}
			continue;
		}

		IOUSBHostDevice* device = new IOUSBHostDevice(&d);
		devices[key] = device;
		const char* name = device->host().product[0] ? device->host().product : "IOUSBHostDevice";
		device->registerInPlane(kIOServicePlane, entryName(name).c_str(), IORegistryEntry::root());
		registry->registerService(device);
		device->publishInterfaces();
		os_log(OS_LOG_DEFAULT, "iokitd: USB device %{public}s (%04x:%04x)", key.first.c_str(),
			device->host().idVendor, device->host().idProduct);
	}

	HostUSBFreeDevices(list, count);
}

}

void HostUSBMonitor::start(ServiceRegistry* registry)
{
	monitor = new Monitor;
	monitor->registry = registry;
	monitor->scan();
	monitor->timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
	dispatch_source_set_timer(monitor->timer, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), NSEC_PER_SEC, NSEC_PER_SEC / 10);
	dispatch_source_set_event_handler(monitor->timer, ^{ monitor->scan(); });
	dispatch_resume(monitor->timer);
}

void HostUSBMonitor::rescan()
{
	if (monitor)
		monitor->scan();
}

void HostUSBMonitor::reEnumerate(IOUSBHostDevice* device)
{
	if (!monitor)
		return;
	for (auto it = monitor->devices.begin(); it != monitor->devices.end(); ++it)
	{
		if (it->second == device)
		{
			monitor->remove(it);
			break;
		}
	}
	monitor->scan();
}

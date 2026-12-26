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

#include "IOHIDProvider.h"
#import <Foundation/Foundation.h>
#include <IOKit/IOKitKeys.h>
#include <cstring>

IOHIDProvider::IOHIDProvider(const char* className, NSDictionary* properties)
	: m_className(className), m_properties([properties copy])
{
}

IOHIDProvider::~IOHIDProvider()
{
	[m_properties release];
}

bool IOHIDProvider::conformsTo(const char* className)
{
	return m_className == className || std::strcmp(className, "IOService") == 0 || IORegistryEntry::conformsTo(className);
}

// The properties of the HID device that the entries above it carry too, under the names they have there
static void copyProperty(NSMutableDictionary* to, NSString* toKey, NSDictionary* from, NSString* fromKey)
{
	if (from[fromKey])
		to[toKey] = from[fromKey];
}

IOHIDProvider* IOHIDProvider::attach(NSDictionary* hid, IOHIDProvider** upper)
{
	const bool usb = [hid[@"Transport"] isEqual: @"USB"];
	NSMutableDictionary* device = [NSMutableDictionary dictionary];
	NSMutableDictionary* interface = [NSMutableDictionary dictionary];

	for (NSMutableDictionary* properties : { device, interface })
	{
		copyProperty(properties, @"locationID", hid, @"LocationID");
		if (!usb)
			continue;
		copyProperty(properties, @"idVendor", hid, @"VendorID");
		copyProperty(properties, @"idProduct", hid, @"ProductID");
		copyProperty(properties, @"bcdDevice", hid, @"VersionNumber");
		copyProperty(properties, @"USB Product Name", hid, @"Product");
		copyProperty(properties, @"USB Vendor Name", hid, @"Manufacturer");
		copyProperty(properties, @"USB Serial Number", hid, @"SerialNumber");
	}
	if (usb)
		interface[@"bInterfaceClass"] = @3;  // HID, the class code of the USB specification

	*upper = new IOHIDProvider(usb ? "IOUSBHostDevice" : "IOService", device);
	(*upper)->registerInPlane(kIOServicePlane, usb ? "IOUSBHostDevice" : "IOHIDProvider", IORegistryEntry::root());
	IOHIDProvider* lower = new IOHIDProvider(usb ? "IOUSBHostInterface" : "IOService", interface);
	lower->registerInPlane(kIOServicePlane, usb ? "IOUSBHostInterface" : "IOHIDInterface", *upper);
	return lower;
}

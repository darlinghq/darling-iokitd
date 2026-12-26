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

#ifndef IOKITD_IOHIDPROVIDER_H
#define IOKITD_IOHIDPROVIDER_H

#include "IORegistryEntry.h"
#include <string>

// The entries an IOHIDDevice hangs below in the service plane. On macOS a USB keyboard or mouse is the child of an
// IOUSBHostInterface, which is the child of an IOUSBHostDevice (ioreg on macOS 26.7.3), and programs walk up from the
// HID device: Apple's HID Utilities sample reads a device's properties only once it has found the entry two levels up.
// GUESS: for a device that is not on USB, two plain IOService entries stand in; macOS has its bus's own classes there.
//
// The entries are only there to be walked: they are not registered services, so matching does not find them.
class IOHIDProvider : public IORegistryEntry
{
public:
	// Attaches the two entries below the root of the service plane and returns the lower one, the parent for the HID
	// device whose properties are given; *upper is the one above it. Both are to be released after they are detached.
	static IOHIDProvider* attach(NSDictionary* hidProperties, IOHIDProvider** upper);

	const char* className() const override { return m_className.c_str(); }
	bool conformsTo(const char* className) override;
	NSDictionary* getProperties() override { return m_properties; }

private:
	IOHIDProvider(const char* className, NSDictionary* properties);
	~IOHIDProvider();

	std::string m_className;
	NSDictionary* m_properties;
};

#endif

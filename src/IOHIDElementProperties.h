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

#ifndef IOKITD_IOHIDELEMENTPROPERTIES_H
#define IOKITD_IOHIDELEMENTPROPERTIES_H

#import <Foundation/NSDictionary.h>
#include <vector>
#include "IOHIDLibUserClient.h"

// The "Elements" and "InputReportElements" registry properties of an IOHIDDevice.
//
// Clients of the old IOHIDLib interface (and anything that reads the registry entry of a device with
// IORegistryEntryCreateCFProperties) get the elements of a device from these properties: "Elements" is the
// tree of collections of the report descriptor, each collection holding its elements in "Elements", and
// "InputReportElements" lists one element per input report with the size of the whole report. The tree is
// the one the user client lists (IOHIDReportDevice::hidElements), one dictionary per cookie.
//
// Returns a copy of properties that has both keys.
NSDictionary* IOHIDAddElementProperties(NSDictionary* properties, const std::vector<IOHIDElementDescription>& elements);

#endif

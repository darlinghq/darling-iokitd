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

#import <Foundation/Foundation.h>
#include "IOHIDElementProperties.h"
#include <map>

// The numbers are 32-bit integers, as in the registry of macOS 10.14 (checked on a keyboard and a mouse).
static NSNumber* num(int64_t v)
{
	return [NSNumber numberWithInt: (int) v];
}

enum {
	kFlagVariable = 0x02,
	kFlagRelative = 0x04,
	kFlagNonLinear = 0x08,
	kFlagWrap = 0x10,
	kFlagNoPreferred = 0x20,
	kFlagNullState = 0x40,
};

static NSMutableDictionary* collectionDictionary(const IOHIDElementDescription& e, uint32_t cookie)
{
	NSMutableDictionary* d = [NSMutableDictionary dictionary];

	d[@"ElementCookie"] = num(cookie);
	d[@"Type"] = num(e.wire.type);
	d[@"CollectionType"] = num(e.wire.collectionType);
	d[@"ReportID"] = num(e.wire.reportID);
	d[@"Usage"] = num(e.wire.usageMin);
	d[@"UsagePage"] = num(e.wire.usagePage);
	d[@"VariableSize"] = num(0);
	d[@"Elements"] = [NSMutableArray array];
	return d;
}

static NSMutableDictionary* leafDictionary(const IOHIDElementDescription& e, uint32_t index)
{
	const IOHIDLibElement& w = e.wire;
	uint32_t count = w.cookieMax - w.cookieMin + 1;
	// The fields that share one usage: the first cookie stands for all of them together, the others
	// are one value each
	bool duplicates = w.duplicateValueSize != 0;
	bool whole = duplicates && index == 0;
	// A range of usages has one cookie per usage
	uint32_t usage = (w.usageMin != w.usageMax || e.arrayUsages) ? w.usageMin + index : w.usageMin;
	if (duplicates)
		usage = w.usageMin;

	NSMutableDictionary* d = [NSMutableDictionary dictionary];
	uint32_t size = w.reportSize;
	uint32_t reportCount = 1;

	if (whole)
	{
		size = w.size;
		reportCount = w.reportCount;
	}
	else if (count == 1 && !duplicates)
	{
		// one element for the whole field
		size = w.size;
		reportCount = w.reportCount;
	}

	d[@"ElementCookie"] = num(w.cookieMin + index);
	d[@"Type"] = num(w.type);
	d[@"Usage"] = num(usage);
	d[@"UsagePage"] = num(w.usagePage);
	d[@"ReportID"] = num(w.reportID);
	d[@"Flags"] = num(w.flags);
	d[@"Min"] = num(w.min);
	d[@"Max"] = num(w.max);
	d[@"ScaledMin"] = num(w.scaledMin);
	d[@"ScaledMax"] = num(w.scaledMax);
	d[@"Size"] = num(size);
	d[@"ReportSize"] = num(w.reportSize);
	d[@"ReportCount"] = num(reportCount);
	d[@"Unit"] = num(w.unit);
	d[@"UnitExponent"] = num(w.unitExponent);
	d[@"VariableSize"] = num(0);
	d[@"IsArray"] = @(!(w.flags & kFlagVariable));
	d[@"IsRelative"] = @((w.flags & kFlagRelative) != 0);
	d[@"IsWrapping"] = @((w.flags & kFlagWrap) != 0);
	d[@"IsNonLinear"] = @((w.flags & kFlagNonLinear) != 0);
	d[@"HasPreferredState"] = @((w.flags & kFlagNoPreferred) == 0);
	d[@"HasNullState"] = @((w.flags & kFlagNullState) != 0);
	if (duplicates && !whole)
		d[@"DuplicateIndex"] = num(index - 1);
	return d;
}

NSDictionary* IOHIDAddElementProperties(NSDictionary* properties, const std::vector<IOHIDElementDescription>& elements)
{
	NSMutableDictionary* result = [NSMutableDictionary dictionaryWithDictionary: properties];
	NSMutableArray* top = [NSMutableArray array];
	NSMutableArray* reports = [NSMutableArray array];
	std::map<uint32_t, NSMutableDictionary*> collections;

	// Elements come in descriptor order, parents before their children
	for (const IOHIDElementDescription& e : elements)
	{
		const IOHIDLibElement& w = e.wire;

		if (e.reportHandler)
		{
			NSMutableDictionary* d = [NSMutableDictionary dictionary];
			d[@"ElementCookie"] = num(w.cookieMin);
			d[@"Type"] = num(w.type);
			d[@"Usage"] = num(0);
			d[@"UsagePage"] = num(0);
			d[@"ReportID"] = num(w.reportID);
			d[@"Size"] = num(w.size);
			d[@"ReportSize"] = num(w.size);
			d[@"ReportCount"] = num(1);
			d[@"VariableSize"] = num(0);
			[reports addObject: d];
			continue;
		}

		for (uint32_t cookie = w.cookieMin; cookie <= w.cookieMax; cookie++)
		{
			NSMutableDictionary* d;
			if (w.type == kIOHIDLibTypeCollection)
			{
				d = collectionDictionary(e, cookie);
				collections[cookie] = d;
			}
			else
				d = leafDictionary(e, cookie - w.cookieMin);

			auto parent = collections.find(w.parentCookie);
			if (w.parentCookie && parent != collections.end())
				[parent->second[@"Elements"] addObject: d];
			else
				[top addObject: d];
		}
	}
	result[@"Elements"] = top;
	result[@"InputReportElements"] = reports;
	return result;
}

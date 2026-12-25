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

#ifndef IOKITD_HOSTHIDQUEUELAYOUT_H
#define IOKITD_HOSTHIDQUEUELAYOUT_H

#include <IOKit/IODataQueueShared.h>
// IOHIDQueueHeader needs the IOKitUser whose IOHIDLib reads it (IOHIDFamily 2238 or later)
#include <IOKit/hid/IOHIDLibUserClient.h>
#include <string.h>

// IOHIDLib of every architecture looks for the queue 8 bytes into the mapping
_Static_assert(sizeof(IOHIDQueueHeader) == 8, "IOHIDQueueHeader size");

// The memory a client maps for a queue: an IOHIDQueueHeader, then the
// IODataQueueMemory, whose queueSize counts neither the header nor the appendix.
static inline size_t iokitd_hid_queue_total(size_t queueSize)
{
	return sizeof(IOHIDQueueHeader) + DATA_QUEUE_MEMORY_HEADER_SIZE + queueSize + DATA_QUEUE_MEMORY_APPENDIX_SIZE;
}

// base has iokitd_hid_queue_total(queueSize) bytes; the header's status stays 0 (never blocked)
static inline IODataQueueMemory* iokitd_hid_queue_init(void* base, size_t queueSize)
{
	IODataQueueMemory* memory = (IODataQueueMemory*) ((char*) base + sizeof(IOHIDQueueHeader));

	memset(base, 0, iokitd_hid_queue_total(queueSize));
	memory->queueSize = queueSize;
	return memory;
}

#endif

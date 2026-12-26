/*
 This file is part of Darling.

 Copyright (C) 2020 Lubos Dolezel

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

#include "IOIterator.h"
#include <IOKit/IOReturn.h>
extern "C" {
#include "iokitmigServer.h"
}

IOIterator::IOIterator(const std::vector<IOObject*>& objects, bool handOutOnce)
: m_objects(objects), m_handOutOnce(handOutOnce)
{
	for (IOObject* object : m_objects)
		object->retain();
}

IOIterator::~IOIterator()
{
	for (IOObject* object : m_objects)
		object->release();
}

void IOIterator::reset()
{
	m_pos = 0;
}

const char* IOIterator::className() const
{
	return "IOUserIterator";
}

void IOIterator::append(IOObject* object)
{
	object->retain();
	m_objects.push_back(object);
}

void IOIterator::remove(IOObject* object)
{
	for (size_t i = m_pos; i < m_objects.size(); i++)
	{
		if (m_objects[i] == object)
		{
			m_objects.erase(m_objects.begin() + i);
			object->release();
			return;
		}
	}
}

IOObject* IOIterator::next()
{
	if (m_pos >= m_objects.size())
		return nullptr;
	if (!m_handOutOnce)
		return m_objects[m_pos++];

	IOObject* object = m_objects[m_pos];
	m_objects.erase(m_objects.begin() + m_pos);
	// The reply to the client still needs the object's port, so let go of it only afterwards
	object->releaseLater();
	return object;
}

kern_return_t is_io_iterator_next
(
	mach_port_t iterator,
	mach_port_t *object
)
{
	IOIterator* iter = dynamic_cast<IOIterator*>(IOObject::lookup(iterator));
	*object = MACH_PORT_NULL;

	if (iter != nullptr)
	{
		IOObject* next = iter->next();
		if (next != nullptr)
		{
			*object = next->port();
			return kIOReturnSuccess;
		}
		else
			return kIOReturnNoDevice;
	}
	else
		return kIOReturnBadArgument;
}

kern_return_t is_io_iterator_reset
(
	mach_port_t iterator
)
{
	IOIterator* iter = dynamic_cast<IOIterator*>(IOObject::lookup(iterator));
	if (!iter)
		return kIOReturnBadArgument;
	else
	{
		iter->reset();
		return kIOReturnSuccess;
	}
}


kern_return_t is_io_iterator_is_valid
(
	mach_port_t iterator,
	boolean_t *is_valid
)
{
	IOIterator* iter = dynamic_cast<IOIterator*>(IOObject::lookup(iterator));
	*is_valid = iter != nullptr;
    return kIOReturnSuccess;
}

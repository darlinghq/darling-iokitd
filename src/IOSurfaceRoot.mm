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
#include "IOSurfaceRoot.h"
#import <Foundation/NSString.h>
#include "iokitd.h"
#include "IOSurface.h"
#include "IODisplayConnectX11.h"
#include <EGL/eglext.h>
#include <IOKit/IOCFUnserialize.h>
#include <stdexcept>
#include <iostream>
#include <cstdlib>

IOSurfaceRoot::IOSurfaceRoot()
{
	// The native display is an Xlib Display. eglGetDisplay() would let Mesa
	// guess the platform from EGL_PLATFORM, which Wayland sessions often set
	// to "wayland"; Mesa then treats the Display as a wl_display and crashes.
	Display* display = IODisplayConnectX11::getDisplay();

	// A NULL display means XOpenDisplay() failed, for example because the X
	// server rejected the connection (unset or stale XAUTHORITY). Do not hand
	// an unchecked NULL to EGL; run without it. createSurface() already
	// reports KERN_FAILURE when hasDisplay() is false.
	if (!display)
	{
		m_display = EGL_NO_DISPLAY;
		std::cerr << "IOSurfaceRoot: cannot open X display "
			<< (std::getenv("DISPLAY") ? std::getenv("DISPLAY") : "(DISPLAY unset)")
			<< " or its :0 fallback; X11 surface acceleration disabled"
			<< std::endl;
		return;
	}

	m_display = eglGetPlatformDisplay(EGL_PLATFORM_X11_KHR, display, NULL);

    if (m_display == EGL_NO_DISPLAY)
        return;

	EGLConfig config;
	int num_config = 0;

	EGLint const attribute_list[] = {
		EGL_RED_SIZE, 1,
		EGL_GREEN_SIZE, 1,
		EGL_BLUE_SIZE, 1,
		EGL_NONE
	};

	// On failure leave m_display as EGL_NO_DISPLAY: hasDisplay() is then false and
	// createSurface() reports KERN_FAILURE instead of using a half-initialised display.
	if (!eglInitialize(m_display, NULL, NULL))
	{
		std::cerr << "IOSurfaceRoot: eglInitialize failed, EGL error 0x" << std::hex << eglGetError() << std::dec << std::endl;
		m_display = EGL_NO_DISPLAY;
		return;
	}

	if (!eglChooseConfig(m_display, attribute_list, &config, 1, &num_config) || num_config < 1)
	{
		std::cerr << "IOSurfaceRoot: eglChooseConfig found no config (" << num_config
			<< "), EGL error 0x" << std::hex << eglGetError() << std::dec << std::endl;
		eglTerminate(m_display);
		m_display = EGL_NO_DISPLAY;
		return;
	}

    eglBindAPI(EGL_OPENGL_API);
}

IOSurfaceRoot::~IOSurfaceRoot()
{
	if (m_display != EGL_NO_DISPLAY)
		eglTerminate(m_display);
}

IOSurfaceRoot* IOSurfaceRoot::instance()
{
	static IOSurfaceRoot instance;
	return &instance;
}

void IOSurfaceRoot::registerSelf(ServiceRegistry* targetServiceRegistry)
{
	targetServiceRegistry->registerService(instance());
	instance()->registerInPlane(kIOServicePlane, "IOSurfaceRoot", IORegistryEntry::root());
}

const char* IOSurfaceRoot::className() const
{
	return "IOSurfaceRoot";
}

NSDictionary* IOSurfaceRoot::matchingDictionary()
{
	return @{
		@"IOProviderClass": @"IOResources",
		@"IOClass": @"IOSurfaceRoot",
		@"IOMatchCategory": @"IOSurfaceRoot",
		@"IOResourceMatch": @"IOBSD",
	};
}

// IOSurfaceRoot is its own user client, as Darling's IOSurface framework uses it (it calls the service as a connection).
// Connect type 0 is the only one: it is what the IOSurface framework of the dyld cache sends. Whether Apple's
// IOSurfaceRoot has other types has not been checked on a real Mac.
IOReturn IOSurfaceRoot::newUserClient(uint32_t type, IOUserClient** client)
{
	if (type != 0)
	{
		*client = nullptr;
		return kIOReturnUnsupported;
	}
	*client = this;
	return kIOReturnSuccess;
}

IOExternalMethod *IOSurfaceRoot::getExternalMethodForIndex(UInt32 index)
{
	// Not const: each entry is bound to this object when it is returned. Selectors the table skips (the enum in
	// IOSurfacePriv.h has gaps and more selectors than iokitd implements) have no func.
	static IOExternalMethod methods[] = {
		[kIOSurfaceMethodCreate] = {
			.func = IOMethod(&IOSurfaceRoot::createSurface),
			.flags = kIOUCStructIStructO,
			.count0 = kIOUCVariableStructureSize,
			.count1 = kIOUCVariableStructureSize,
		},
		[kIOSurfaceMethodRelease] = {
			.func = IOMethod(&IOSurfaceRoot::releaseSurface),
			.flags = kIOUCScalarIScalarO,
			.count0 = 1,
			.count1 = 0,
		},
		[kIOSurfaceMethodLock] = {
			.func = IOMethod(&IOSurfaceRoot::lockSurface),
			.flags = kIOUCStructIStructO,
			.count0 = 8,
			.count1 = 0,
		},
		[kIOSurfaceMethodUnlock] = {
			.func = IOMethod(&IOSurfaceRoot::unlockSurface),
			.flags = kIOUCStructIStructO,
			.count0 = 8,
			.count1 = 0,
		},
		[kIOSurfaceMethodLookupByID] = {
			.func = IOMethod(&IOSurfaceRoot::lookupById),
			.flags = kIOUCScalarIStructO,
			.count0 = 1,
			.count1 = kIOUCVariableStructureSize,
		},
		[kIOSurfaceMethodIncrementUseCount] = {
			.func = IOMethod(&IOSurfaceRoot::incrementSurfaceUseCount),
			.flags = kIOUCScalarIScalarO,
			.count0 = 1,
			.count1 = 0,
		},
		[kIOSurfaceMethodDecrementUseCount] = {
			.func = IOMethod(&IOSurfaceRoot::decrementSurfaceUseCount),
			.flags = kIOUCScalarIScalarO,
			.count0 = 1,
			.count1 = 0,
		},
		[kIOSurfaceMethodCreateByMachPort] = {
			.func = IOMethod(&IOSurfaceRoot::lookupByMachPort),
			.flags = kIOUCScalarIStructO,
			.count0 = 1,
			.count1 = kIOUCVariableStructureSize,
		},
		[kIOSurfaceMethodCreateMachPort] = {
			.func = IOMethod(&IOSurfaceRoot::getSurfaceMachPort),
			.flags = kIOUCScalarIScalarO,
			.count0 = 1,
			.count1 = 1,
		},
	};

	registerCaller();

	if (index >= sizeof(methods)/sizeof(IOExternalMethod) || !methods[index].func)
		return nullptr;

	methods[index].object = this;
	return &methods[index];
}

IOReturn IOSurfaceRoot::createSurface(const void* inputData, void* outputData, IOByteCount inputCount, IOByteCount* outputCount)
{
	// This method does not describe the surface it makes. The reply buffer arrives with the client's capacity as
	// its size and holds stale bytes of this process's stack; leaving the size alone would hand them to the client
	// as a reply, and the IOSurface framework can take them for a complete surface description. An empty reply
	// tells it to allocate the surface itself.
	*outputCount = 0;

	if (!hasDisplay())
		return KERN_FAILURE;
		
	CFStringRef errorString;
	CFTypeRef cf = IOCFUnserializeBinary(static_cast<const char*>(inputData), inputCount, nullptr, 0, &errorString);

	if (!cf)
	{
		CFShow(errorString);
		CFRelease(errorString);
		return KERN_INVALID_ARGUMENT;
	}
	if (CFGetTypeID(cf) != CFDictionaryGetTypeID())
	{
		CFRelease(cf);
		return KERN_INVALID_ARGUMENT;
	}

	IOReturn ret = KERN_SUCCESS;
	
	try
	{
		IOSurface* surface = new IOSurface(m_nextSurfaceID++, (NSDictionary*) cf);
	}
	catch (const std::exception& e)
	{
		std::cerr << "Error in IOSurfaceRoot::createSurface(): " << e.what() << std::endl;
		ret = KERN_INVALID_ARGUMENT;
	}

	CFRelease(cf);
	return ret;
}

IOReturn IOSurfaceRoot::releaseSurface(IOSurfaceID surfaceID)
{
	return KERN_NOT_SUPPORTED;
}

IOReturn IOSurfaceRoot::lockSurface(const _IOSurfaceLockUnlock* inputData, void* outputData, IOByteCount inputCount, IOByteCount* outputCount)
{
	return KERN_NOT_SUPPORTED;
}

IOReturn IOSurfaceRoot::unlockSurface(const _IOSurfaceLockUnlock* inputData, void* outputData, IOByteCount inputCount, IOByteCount* outputCount)
{
	return KERN_NOT_SUPPORTED;
}

IOReturn IOSurfaceRoot::lookupById(IOSurfaceID surfaceID, void* outputData, IOByteCount* outputCount)
{
	return KERN_NOT_SUPPORTED;
}

IOReturn IOSurfaceRoot::incrementSurfaceUseCount(IOSurfaceID surfaceID)
{
	return KERN_NOT_SUPPORTED;
}

IOReturn IOSurfaceRoot::decrementSurfaceUseCount(IOSurfaceID surfaceID)
{
	return KERN_NOT_SUPPORTED;
}

IOReturn IOSurfaceRoot::lookupByMachPort(mach_port_t remoteMachPort, void* outputData, IOByteCount* outputCount)
{
	return KERN_NOT_SUPPORTED;
}

IOReturn IOSurfaceRoot::getSurfaceMachPort(IOSurfaceID surfaceID, mach_port_t* remoteMachPort)
{
	return KERN_NOT_SUPPORTED;
}

void IOSurfaceRoot::registerCaller()
{
	if (m_processes.find(g_iokitCurrentCallerPID) != m_processes.end())
		return; // Already registered

	RegisteredProcess proc;
	const pid_t caller = g_iokitCurrentCallerPID;
	proc.pid = caller;
	proc.procSource = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, caller, DISPATCH_PROC_EXIT, dispatch_get_main_queue());

	dispatch_source_set_event_handler(proc.procSource, ^{
		callerDied(caller);
		dispatch_source_cancel(proc.procSource);
	});
	dispatch_resume(proc.procSource);

	m_processes.emplace(proc.pid, std::move(proc));
}

void IOSurfaceRoot::callerDied(pid_t pid)
{
	auto it = m_processes.find(pid);
	if (it == m_processes.end())
		return; // Shouldn't happen

	RegisteredProcess& proc = it->second;
	dispatch_release(proc.procSource);

	for (auto& [surfaceID, mapping] : proc.surfaces)
	{
		auto itSurface = m_surfaces.find(surfaceID);
		if (itSurface == m_surfaces.end())
			continue;

		while (mapping.useCount > 0)
		{
			itSurface->second->decrementUseCount();
			mapping.useCount--;
		}

		itSurface->second->release();
	}

	m_processes.erase(it);
}

void IOSurfaceRoot::surfaceDestroyed(IOSurfaceID myId)
{
	m_surfaces.erase(myId);
}

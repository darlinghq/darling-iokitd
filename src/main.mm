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

#include <unistd.h>
#include <os/log.h>
#include <liblaunch/bootstrap.h>
#include <dispatch/dispatch.h>
#include <dispatch/private.h>
#include <mach/mach.h>
#include <mach/host_special_ports.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/pwr_mgt/IOPMLibPrivate.h>
#include <bsm/libbsm.h>
#include <cstdlib>
#include "iokitd.h"
#include "iokitmig.h"
#include "IOObject.h"
#include "IODisplayConnectX11.h"
#include "IODisplayConnectDRM.h"
#include "IOHostGPU.h"
#include "IOHostBlockStorage.h"
#include "PowerAssertions.h"
#include "IOSurfaceRoot.h"
#include "IOPlatformExpertDevice.h"
#include "IOPMrootDomain.h"
#include "HostInputMonitor.h"
#include "HostUSBMonitor.h"

extern "C" {
#include "iokitmigServer.h"
#include "iokitDispatch.h"
#include "powermanagementServer.h"
}

static const char* SERVICE_NAME = "org.darlinghq.iokitd";
mach_port_t g_masterPort, g_powerManagementPort;

static void discoverAllDevices();

int main(int argc, const char** argv)
{
	mach_port_t bs;
	kern_return_t ret;

	ret = bootstrap_check_in(bootstrap_port, SERVICE_NAME, &g_masterPort);

	if (ret != KERN_SUCCESS)
	{
		os_log_error(OS_LOG_DEFAULT, "%d bootstrap_check_in(%s) failed with error %d", getpid(), SERVICE_NAME, ret);
		return 1;
	}

	// Publish the port as the host's IO main port, so that host_get_io_main() and host_get_io_master()
	// return it. A restarted iokitd replaces the previous registration.
	ret = mach_port_insert_right(mach_task_self(), g_masterPort, g_masterPort, MACH_MSG_TYPE_MAKE_SEND);
	if (ret == KERN_SUCCESS)
		ret = host_set_special_port(mach_host_self(), HOST_IO_MASTER_PORT, g_masterPort);
	if (ret != KERN_SUCCESS)
		os_log_error(OS_LOG_DEFAULT, "%d registering the IO main port failed with error %d", getpid(), ret);

	ret = bootstrap_check_in(bootstrap_port, kIOPMServerBootstrapName, &g_powerManagementPort);

	if (ret != KERN_SUCCESS)
	{
		os_log_error(OS_LOG_DEFAULT, "%d bootstrap_check_in(%s) failed with error %d", getpid(), SERVICE_NAME, ret);
		return 1;
	}

	// Build IOKit registry here
	discoverAllDevices();
	initPM();

	dispatch_queue_t queue = dispatch_get_main_queue();

	////////////////////////////////
	// IOKit main port            //
	////////////////////////////////
	dispatch_source_t portSource = dispatch_source_create(DISPATCH_SOURCE_TYPE_MACH_RECV, g_masterPort, 0, queue);

	if (!portSource)
	{
		os_log_error(OS_LOG_DEFAULT, "%d dispatch_source_create() failed for main port", getpid());
		return 1;
	}

	dispatch_source_set_event_handler(portSource, ^{
		dispatch_mig_server(portSource, is_iokit_subsystem.maxsize, iokitSaveAuditTrail);
	});

	////////////////////////////////
	// powerd main port           //
	////////////////////////////////
	dispatch_source_t pwrMgmtPortSource = dispatch_source_create(DISPATCH_SOURCE_TYPE_MACH_RECV, g_powerManagementPort, 0, queue);

	if (!pwrMgmtPortSource)
	{
		os_log_error(OS_LOG_DEFAULT, "%d dispatch_source_create() failed for pwr mgmt main port", getpid());
		return 1;
	}

	dispatch_source_set_event_handler(pwrMgmtPortSource, ^{
		dispatch_mig_server(pwrMgmtPortSource, _powermanagement_subsystem.maxsize, powermanagement_server); // FIXME
	});

	dispatch_resume(portSource);
	dispatch_resume(pwrMgmtPortSource);

	IOPMrootDomain::instance()->startHostSleepMonitor();
	HostInputMonitor::start(ServiceRegistry::instance());
	HostUSBMonitor::start(ServiceRegistry::instance());

	os_log(OS_LOG_DEFAULT, "iokitd up and running.");

	dispatch_main();
	return 0;
}

static void discoverAllDevices()
{
	ServiceRegistry* registry = ServiceRegistry::instance();
	// Trick to make sure the root object gets instantiated first and gets the lowest ID
	IORegistryEntry::root();
	IOPlatformExpertDevice::registerSelf(registry);
	// Before the displays, which are attached to their GPU
	const char* pciIDs[] = {
		"/Volumes/SystemRoot/usr/share/hwdata/pci.ids",
		"/Volumes/SystemRoot/usr/share/misc/pci.ids",
		"/Volumes/SystemRoot/usr/share/pci.ids",
		nullptr
	};
	IOHostGPU::registerSelf(registry, "/Volumes/SystemRoot/sys/class/drm", pciIDs);
	DarlingGPURegistry::registerSelf(registry);
	// The connectors of the host's DRM devices are the primary source of displays. XRandR
	// outputs are published only if DRM shows none (Xvfb, a nested or remote X server), so
	// that a display is never published twice.
	size_t drmDisplays = IODisplayConnectDRM::discoverDevices(registry);
	IODisplayConnectX11::discoverDevices(registry, drmDisplays == 0);
	IOBlockStorageDriver::registerSelf(registry);
	IOSurfaceRoot::registerSelf(registry);
	IOPMrootDomain::registerSelf(registry);
}

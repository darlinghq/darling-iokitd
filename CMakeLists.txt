project(iokitd)

add_compile_options(
	-Wno-gcc-compat
)

add_definitions(-DIOKIT=1 -DIOKIT_ALL_IPC=1 -DIOKIT_SERVER_VERSION=20150101)
add_definitions(-nostdinc)

find_package(X11 REQUIRED)
if (NOT X11_Xrandr_FOUND)
	message(FATAL "XRandR not found")
endif (NOT X11_Xrandr_FOUND)

include_directories(
	${X11_INCLUDE_DIR}
	${X11_Xrandr_INCLUDE_PATH}
)
include_directories(BEFORE ${CMAKE_CURRENT_BINARY_DIR})
# iokit32_types.h, imported by the generated 32-bit server
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/src)
# dserver_platform_identity_t, used by libsystem_kernel's __darling_get_platform_identity
include_directories(${CMAKE_SOURCE_DIR}/src/external/darlingserver/include)

# The host's libdbus-1, used through the dbus wrapper library
find_package(PkgConfig REQUIRED)
pkg_check_modules(PC_DBUS REQUIRED dbus-1)
include_directories(${PC_DBUS_INCLUDE_DIRS})

mig(iokitmig.defs)
# Requests of 32-bit clients (shares its message ids with iokitmig.defs, so no
# second xtrace library)
set(MIG_NO_XTRACE 1)
mig(iokitmig32.defs)
unset(MIG_NO_XTRACE)
# Requests that have no XNU counterpart, shared with the client library
set(MIG_NO_XTRACE 1)
mig(iokitdarling.defs)
unset(MIG_NO_XTRACE)
mig(powermanagement.defs)

# Every out-of-line reply buffer is a fresh vm_allocate() in a user-space MIG
# server. The xnu defs leave deallocate=FALSE because the kernel consumes the
# buffer on copyout; user-space servers must send these replies with
# deallocate=TRUE or they leak the reply pages.
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/iokitmigServerDealloc.c
	COMMAND sed "s/deallocate =  FALSE/deallocate = TRUE/"
		${CMAKE_CURRENT_BINARY_DIR}/iokitmigServer.c > ${CMAKE_CURRENT_BINARY_DIR}/iokitmigServerDealloc.c
	DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/iokitmigServer.c VERBATIM)

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -std=c++17")

set(iokitd_sources
	src/main.mm
	src/stubs.c
	src/stubs-powermanagement.c
	src/iokitd.cpp
	src/ServiceRegistry.mm
	src/IOObject.cpp
	src/IOIterator.cpp
	src/IOService.mm
	src/IORegistryEntry.mm
	src/IODisplayConnect.mm
	src/IODisplayConnectX11.mm
	src/IODisplayConnectDRM.mm
	src/HostDisplay.c
	src/PowerAssertions.mm
	src/PowerSources.mm
	src/PowerAssertionsX11.mm
	src/IOPMrootDomain.mm
	src/HostBus.c
	src/HostPowerInhibit.c
	src/LogindSleep.c
	src/IOSurfaceRoot.mm
	src/IOSurface.mm
	src/IOUserClient.mm
	src/IOInterestNotification.mm
	src/IOUserClientApple.mm
	src/IOPlatformExpertDevice.mm
	src/IOServiceNotification.mm
	src/IOHIDGamepadDevice.mm
	src/IOHIDLibUserClient.mm
	src/IOHIDDeviceMatching.mm
	src/IOHIDElementProperties.mm
	src/IOHIDInputDevice.mm
	src/IOHIDDescriptorDevice.mm
	src/HostHIDDescriptor.c
	src/HostHIDDevice.c
	src/HostGamepad.c
	src/HostInputIdentity.c
	src/IOHIDHostIdentity.mm
	src/HostInput.c
	src/HostInputMonitor.mm
	src/IOHostGPU.mm
	src/IOHostBlockStorage.mm
	${CMAKE_CURRENT_BINARY_DIR}/iokitmigServerDealloc.c
	${CMAKE_CURRENT_BINARY_DIR}/iokitmig32Server.c
	${CMAKE_CURRENT_BINARY_DIR}/iokitdarlingServer.c
	src/iokitDispatch.cpp
	src/IOAsyncCompletion.cpp
	${CMAKE_CURRENT_BINARY_DIR}/powermanagementServer.c
	${CMAKE_CURRENT_SOURCE_DIR}/../IOKitUser/IOCFSerialize.c
	${CMAKE_CURRENT_SOURCE_DIR}/../IOKitUser/IOCFUnserialize.tab.c
)

add_darling_executable(iokitd ${iokitd_sources})
target_link_libraries(iokitd cxx bsm.0 CoreFoundation Foundation IOKit X11 XRandR Xext EGL GL IOSurface dbus)

install(TARGETS iokitd DESTINATION libexec/darling/usr/sbin)
install(FILES org.darlinghq.iokitd.plist DESTINATION libexec/darling/System/Library/LaunchDaemons)


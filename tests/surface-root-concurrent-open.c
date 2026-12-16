// Copyright (C) 2026 Lubos Dolezel
//
// Guest test (Darling): processes that look up and open IOSurfaceRoot at the same moment must all succeed, and
// the registry daemon must stay up while they come and go.
//
// IOSurfaceRoot is found and opened through IOKit's public interface; on macOS any number of processes can do
// that at once, and one process leaving never affects another. Run this right after `darling shutdown`, so
// the clients are the first IOKit users of a new container. The parent does not use IOKit itself: it starts
// several rounds of clients, each client looking for IOSurfaceRoot, opening it, closing it and releasing
// everything, and it requires every client to succeed and iokitd to be the same process before and after.
// Prints PASS or the first FAIL; exit status 0 on PASS. Links against Darling's IOKit.
#include <libproc.h>
#include <mach/mach.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef mach_port_t io_object_t, io_iterator_t, io_service_t, io_connect_t;

extern char** environ;
extern kern_return_t IOMasterPort(mach_port_t, mach_port_t*);
extern void* IOServiceMatching(const char*);
extern kern_return_t IOServiceGetMatchingServices(mach_port_t, void*, io_iterator_t*);
extern io_object_t IOIteratorNext(io_iterator_t);
extern kern_return_t IOServiceOpen(io_service_t, task_t, uint32_t, io_connect_t*);
extern kern_return_t IOServiceClose(io_connect_t);
extern kern_return_t IOObjectRelease(io_object_t);

#define kClients 8
#define kRounds 3

static int client(void)
{
	mach_port_t master = MACH_PORT_NULL;
	io_iterator_t iter = MACH_PORT_NULL;
	kern_return_t kr = IOMasterPort(MACH_PORT_NULL, &master);
	if (kr != KERN_SUCCESS) {
		printf("client %d: IOMasterPort failed 0x%x\n", (int) getpid(), kr);
		return 1;
	}
	kr = IOServiceGetMatchingServices(master, IOServiceMatching("IOSurfaceRoot"), &iter);
	if (kr != KERN_SUCCESS) {
		printf("client %d: IOServiceGetMatchingServices failed 0x%x\n", (int) getpid(), kr);
		return 1;
	}
	io_service_t service = IOIteratorNext(iter);
	if (!MACH_PORT_VALID(service)) {
		printf("client %d: IOSurfaceRoot not found\n", (int) getpid());
		return 1;
	}
	io_connect_t connect = MACH_PORT_NULL;
	kr = IOServiceOpen(service, mach_task_self(), 0, &connect);
	if (kr != KERN_SUCCESS) {
		printf("client %d: IOServiceOpen failed 0x%x\n", (int) getpid(), kr);
		return 1;
	}
	IOServiceClose(connect);
	IOObjectRelease(connect);
	IOObjectRelease(service);
	IOObjectRelease(iter);
	return 0;
}

static pid_t findIokitd(void)
{
	pid_t pids[4096];
	int bytes = proc_listpids(PROC_ALL_PIDS, 0, pids, sizeof(pids));
	for (int i = 0; i < bytes / (int) sizeof(pid_t); i++) {
		char name[256];
		if (pids[i] > 0 && proc_name(pids[i], name, sizeof(name)) > 0 && strcmp(name, "iokitd") == 0)
			return pids[i];
	}
	return -1;
}

int main(int argc, char** argv)
{
	if (argc > 1 && !strcmp(argv[1], "client"))
		return client();

	pid_t daemon = findIokitd();
	if (daemon < 0) {
		printf("FAIL: iokitd is not running\n");
		return 1;
	}
	for (int round = 0; round < kRounds; round++) {
		pid_t pids[kClients];
		int failures = 0;
		for (int i = 0; i < kClients; i++) {
			char* args[] = { argv[0], "client", NULL };
			int rc = posix_spawn(&pids[i], argv[0], NULL, NULL, args, environ);
			if (rc) {
				printf("FAIL: cannot start client %d (%d)\n", i, rc);
				return 1;
			}
		}
		for (int i = 0; i < kClients; i++) {
			int status = 0;
			if (waitpid(pids[i], &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
				failures++;
		}
		if (failures) {
			printf("FAIL: round %d: %d of %d concurrent clients could not open IOSurfaceRoot\n", round, failures, kClients);
			return 1;
		}
		if (findIokitd() != daemon) {
			printf("FAIL: round %d: iokitd (pid %d) went away while its clients left\n", round, (int) daemon);
			return 1;
		}
	}
	printf("PASS\n");
	return 0;
}

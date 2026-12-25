/*
 Copyright (C) 2026 Lubos Dolezel

 The two sides of an IOHIDQueue's shared memory, run by host-hid-queue.py.
 The writer is iokitd (HostHIDQueueLayout.h and IODataQueueEnqueue), the reader
 finds the queue the way IOHIDLib's IOHIDQueueClass.mm does.
*/
#include "HostHIDQueueLayout.h"
#include "IODataQueueClientPrivate.h"
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>

static int failed;

static void check(int ok, const char* what)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		failed = 1;
	fflush(stdout);
}

static int sends;
static mach_port_t sentTo;

kern_return_t mach_msg(mach_msg_header_t* msg, int option, mach_msg_size_t sendSize, mach_msg_size_t receiveSize,
	mach_port_t receiveName, unsigned timeout, mach_port_t notify)
{
	sends++;
	sentTo = msg->msgh_remote_port;
	return KERN_SUCCESS;
}

// An entry of 16 bytes: the size word and 12 bytes of data
#define DATA 12
#define ENTRY (DATA + DATA_QUEUE_ENTRY_HEADER_SIZE)

struct queue
{
	char* base;
	size_t total;
	IODataQueueMemory* writer;
	IODataQueueMemory* reader;
	uint32_t written, read;
};

static struct queue make(size_t queueSize)
{
	struct queue q = { 0 };

	q.total = iokitd_hid_queue_total(queueSize);
	// exactly the mapping, so AddressSanitizer sees anything beyond it
	q.base = malloc(q.total);
	memset(q.base, 0xaa, q.total);
	q.writer = iokitd_hid_queue_init(q.base, queueSize);
	q.reader = (IODataQueueMemory*) (q.base + sizeof(IOHIDQueueHeader));
	IODataQueueSetNotificationPort(q.writer, 42);
	sends = 0;
	return q;
}

static IOReturn put(struct queue* q)
{
	uint32_t data[DATA / 4] = { q->written, ~q->written, q->written };
	IOReturn result = IODataQueueEnqueue(q->writer, data, DATA);

	if (result == kIOReturnSuccess)
		q->written++;
	return result;
}

// Takes the oldest entry and tells whether it is the next one written
static int get(struct queue* q)
{
	uint32_t data[DATA / 4] = { 0 }, size = DATA;
	IODataQueueEntry* peek = IODataQueuePeek(q->reader);

	if (!peek || peek->size != DATA || IODataQueueDequeue(q->reader, data, &size) != kIOReturnSuccess)
		return 0;
	int same = size == DATA && data[0] == q->read && data[1] == ~q->read && data[2] == q->read;
	q->read++;
	return same;
}

static int drain(struct queue* q)
{
	int ok = 1;

	while (ok && q->read < q->written)
		ok = get(q);
	return ok && !IODataQueuePeek(q->reader) && IODataQueueDequeue(q->reader, NULL, NULL) == kIOReturnUnderrun;
}

static void layout(void)
{
	const size_t queueSize = 4 * ENTRY;
	struct queue q = make(queueSize);
	// IOHIDQueueClass.mm, _queueMemorySize
	size_t clientSize = q.total - sizeof(IOHIDQueueHeader) - DATA_QUEUE_MEMORY_HEADER_SIZE - DATA_QUEUE_MEMORY_APPENDIX_SIZE;

	check(q.writer == q.reader, "the client looks for the queue where it is");
	check(((IOHIDQueueHeader*) q.base)->status == 0, "the status of the header is 0");
	check(q.reader->queueSize == queueSize && clientSize == queueSize, "the client computes the size of the queue");
	check(q.reader->head == 0 && q.reader->tail == 0 && !IODataQueueDataAvailable(q.reader), "a new queue is empty");
	char* appendix = (char*) q.reader + DATA_QUEUE_MEMORY_HEADER_SIZE + q.reader->queueSize;
	check(appendix + DATA_QUEUE_MEMORY_APPENDIX_SIZE <= q.base + q.total, "the appendix is inside the mapping");
	free(q.base);
}

static void fill(void)
{
	struct queue q = make(4 * ENTRY);
	int ok = 1;

	for (int i = 0; i < 4; i++)
		ok = ok && put(&q) == kIOReturnSuccess;
	check(ok && q.reader->tail == q.reader->queueSize, "entries fill the queue exactly, the tail at its end");
	check(sends == 1 && sentTo == 42, "one notification for becoming non empty");
	check(put(&q) == kIOReturnOverrun, "a full queue overruns");
	check(get(&q) && get(&q), "the oldest entries come first");
	check(put(&q) == kIOReturnSuccess, "the writer sees the head of the reader");
	check(q.reader->tail == ENTRY, "with no room for a size word at the end the entry goes to the start");
	check(drain(&q), "the reader follows the wrap and drains the queue");
	sends = 0;
	check(put(&q) == kIOReturnSuccess && put(&q) == kIOReturnSuccess && sends == 1,
		"one notification again after the queue was drained");
	check(drain(&q), "those entries are read too");
	free(q.base);
}

// spare: bytes at the end of the queue that no entry fits in
static void wrap(size_t spare, const char* what)
{
	struct queue q = make(4 * ENTRY + spare);
	int ok = 1;

	for (int i = 0; i < 4; i++)
		ok = ok && put(&q) == kIOReturnSuccess;
	ok = ok && get(&q) && get(&q);
	ok = ok && put(&q) == kIOReturnSuccess && q.reader->tail == ENTRY;
	check(ok && drain(&q), what);
	free(q.base);
}

// The queue is empty with head and tail at its end
static void emptyAtEnd(void)
{
	struct queue q = make(4 * ENTRY);
	int ok = 1;

	for (int i = 0; i < 4; i++)
		ok = ok && put(&q) == kIOReturnSuccess;
	ok = ok && drain(&q) && q.reader->head == q.reader->queueSize;
	sends = 0;
	ok = ok && put(&q) == kIOReturnSuccess && sends == 1;
	check(ok && drain(&q), "a queue drained at its end takes the next entry at the start");
	free(q.base);
}

int main(void)
{
	layout();
	fill();
	wrap(2, "wrap with a remainder too small for a size word");
	wrap(8, "wrap with a size word left at the end");
	emptyAtEnd();
	printf("%s\n", failed ? "FAIL" : "PASS");
	return failed;
}

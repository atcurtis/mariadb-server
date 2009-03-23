/* Copyright (C) 2000-2008 MySQL AB

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA */

#include "Engine.h"
#if PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 0
//#warning performance tree: standard system memory manager used.

/******* system includes *******/
#include <stdio.h>
#include <memory.h>
// 0: compiled out
// 1: print on shutdown
#define DEBUG_STDSYS_CACHE_FINALFILEIO 0

#if DEBUG_STDSYS_CACHE_FINALFILEIO > 0
#  include <stdlib.h>
#endif // DEBUG_STDSYS_CACHE_FINALFILEIO > 0

/******* project includes *******/
#include "atomic64.h"
#include "atomicfast.h"
#include "MemMgr.h"
#include "InfoTable.h"
#include "SQLError.h"
#include "Thread.h"

/******* global defines *******/
#define SYSTEM_CACHE_STATIC static

/* ******* ******* ******* */
#if PERFORMANCE_TREE_MEMORY_ALLOCATOR_STATS == 1
#  define ALLOCATOR_STATS_SET(_atomic, _val) atomicfast_set(_atomic,_val);
#  define ALLOCATOR_STATS_INC(_atomic) atomicfast_inc(_atomic)
#  define ALLOCATOR_STATS_INC_RET(_atomic) atomicfast_inc_return(_atomic)
#  define ALLOCATOR_STATS_READ(_atomic) atomicfast_read(_atomic)
#  define ALLOCATOR_STATS_CALL_ARG(_arg) , _arg
#  define ALLOCATOR_STATS_DEF_ARG(_arg) , atomicfast_t *_arg
#else // PERFORMANCE_TREE_MEMORY_ALLOCATOR_STATS == 1
#  define ALLOCATOR_STATS_SET(_atomic, _val) {}
#  define ALLOCATOR_STATS_INC(_atomic) {}
#  define ALLOCATOR_STATS_INC_RET(_atomic) (0)
#  define ALLOCATOR_STATS_READ(_atomic) (0)
#  define ALLOCATOR_STATS_CALL_ARG(_arg)
#  define ALLOCATOR_STATS_DEF_ARG(_arg)
#endif // PERFORMANCE_TREE_MEMORY_ALLOCATOR_STATS == 1

/******* global variables *******/
MemMgr		generalMemoryPool;
MemMgr		recordMemoryPool;
int			recordMemoryPoolAgeShift=0;

#if DEBUG_STDSYS_CACHE_FINALFILEIO > 0
static uint64 recordMemoryPoolAllocMax=0; // only used if LIMIT is NOT used
#endif // DEBUG_STDSYS_CACHE_FINALFILEIO > 0

MemMgr::MemMgr(void)
{
	atomic64_set(&(activeBytes),0);
}

MemMgr::MemMgr(void* arg1, void* arg2)
{
	MemMgr();
}

MemMgr::~MemMgr(void)
{
#if DEBUG_STDSYS_CACHE_FINALFILEIO > 0
#define MEMMGR_FINAL_FILE  "/tmp/MemMgrV0.Final"
	SYSTEM_CACHE_STATIC FILE         *finalMemMgrFile=NULL;
	finalMemMgrFile = fopen(MEMMGR_FINAL_FILE, "a");
	setlinebuf(finalMemMgrFile);
	{
		uint64 ActMem=atomic64_read(&(activeBytes));
		fprintf(finalMemMgrFile, "RecordMemoryPool: memoryLimit=%llu dualStallLimit=%llu stallLimit=%llu groupByteMask=%llu activeBytes=%llu\n",
				recordMemoryPool.memoryLimit,
				recordMemoryPool.dualStallLimit,
				recordMemoryPool.stallLimit,
				recordMemoryPool.groupByteMask, ActMem);
		fprintf(finalMemMgrFile, "RecordMemoryPool: RecPoolMax=%llu\n",
				recordMemoryPoolAllocMax);
		fclose(finalMemMgrFile);
	}
#endif // DEBUG_STDSYS_CACHE_FINALFILEIO > 0
}

/* ******* ******* ******* */
void MemMgr::analyze(InfoTable *summaryTable, InfoTable *detailTable)
{
	if (summaryTable)
		{
		int n = 0;
uint64 ActMem=atomic64_read(&(activeBytes));
uint64 TotMem=atomicfast_read(&(totalAllocBytes));

uint64 StallCnt=atomicfast_read(&(stallCount));
uint64 AllocCnt=ALLOCATOR_STATS_READ(&(allocCount));
uint64 DeAllocCnt=ALLOCATOR_STATS_READ(&(deAllocCount));
uint64 MissedAllocCnt=ALLOCATOR_STATS_READ(&(missedAllocCount));
uint64 MissedDeAllocCnt=ALLOCATOR_STATS_READ(&(missedDeAllocCount));
uint64 LargeBypassCnt=ALLOCATOR_STATS_READ(&(largeBypassAllocCount));

		summaryTable->putInt64(n++, ActMem); // current bytes
		summaryTable->putInt64(n++, ActMem);
		summaryTable->putInt64(n++, TotMem);
		summaryTable->putInt64(n++, StallCnt);
		summaryTable->putInt64(n++, 0); // overhead bytes
		summaryTable->putInt64(n++, AllocCnt);
		summaryTable->putInt64(n++, DeAllocCnt);
		summaryTable->putInt64(n++, MissedAllocCnt);
		summaryTable->putInt64(n++, MissedDeAllocCnt);
		summaryTable->putInt64(n++, LargeBypassCnt);
		summaryTable->putRecord();
		}
}

/* ******* ******* ******* */
#ifdef MEM_DEBUG
void* MemMgr::allocate(size_t Size, const char *file, int line)
#else // MEM_DEBUG
void* MemMgr::allocate(size_t Size)
#endif // MEM_DEBUG
{
	void *returnMemAddr;
	size_t Received;
	uint64 ActMem, NextMem;

	// see if we are limiting memory
	if (memoryLimit != 0) {
		ActMem=atomic64_read(&(activeBytes));
		NextMem = ActMem + Size;

#if DEBUG_STDSYS_CACHE_FINALFILEIO > 0
		if (ActMem > recordMemoryPoolAllocMax) {
			recordMemoryPoolAllocMax = ActMem;
		}
#endif // DEBUG_STDSYS_CACHE_FINALFILEIO > 0
		if (NextMem > memoryLimit) {
			static char MsgBuf[100];
			snprintf(MsgBuf,90, "record memory is exhausted %llu (%llu + %zu) > %llu",
						NextMem,
						ActMem, Size, memoryLimit);
			throw SQLError(OUT_OF_RECORD_MEMORY_ERROR, MsgBuf);
		}
	} else {
		NextMem = 0;
	}

	// get the memory
	returnMemAddr = MemMgrV0Allocate(Size, &Received);

	// update status of manager for the new allocate
	if (returnMemAddr != NULL) {
		atomic64_add(Received, &(activeBytes));
	}

	// see if it is time to trigger a scavenger run
	if (this == &recordMemoryPool) {
		uint64 NewTotal;
		NewTotal = atomicfast_add_return(Received, &(recordMemoryPool.totalAllocBytes));
		if ((NewTotal & groupByteMask) != ((NewTotal - Received) & groupByteMask)) {
			recordMemoryPoolAgeShift ++;
		}
	}
	if (memoryLimit != 0) {
		if (NextMem > stallLimit) {
			Thread *thread = Thread::getThread("MemMgr::allocate");
			atomicfast_inc(&(stallCount));
			if (NextMem > dualStallLimit) {
				atomicfast_inc(&(stallCount)); // this one counts as two
				thread->sleepNano(200 * 1000); // micro-seconds
			} else {
				thread->sleepNano(100 * 1000); // micro-seconds
			}
		}
	}

	return(returnMemAddr);
}

/* ******* ******* ******* */
#ifdef MEM_DEBUG
void MemMgr::release(void* releaseMemAddr, const char *file, int line)
#else // MEM_DEBUG
void MemMgr::release(void* releaseMemAddr)
#endif // MEM_DEBUG
{
	size_t Bytes;
	Bytes = MemMgrV0Release(releaseMemAddr);
	if (Bytes != 0) {
		atomic64_sub(Bytes, &(activeBytes));
	}
}

/* ******* ******* ******* */
#ifdef MEM_DEBUG
void* MemMgrPoolAllocate(MemMgr *pool, size_t Wanted, const char *file, int line)
#else // MEM_DEBUG
void* MemMgrPoolAllocate(MemMgr *pool, size_t Wanted)
#endif // MEM_DEBUG
{
#ifdef MEM_DEBUG
	return (pool->allocate(Wanted, NULL, 0));
#else // MEM_DEBUG
	return (pool->allocate(Wanted));
#endif // MEM_DEBUG
}

/* ******* ******* ******* */
#ifdef MEM_DEBUG
void MemMgrPoolRelease(MemMgr *pool, void *releaseMemAddr, const char *file, int line)
#else // MEM_DEBUG
void MemMgrPoolRelease(MemMgr *pool, void *releaseMemAddr)
#endif // MEM_DEBUG
{
#ifdef MEM_DEBUG
	pool->release(releaseMemAddr,NULL,0);
#else // MEM_DEBUG
	pool->release(releaseMemAddr);
#endif // MEM_DEBUG
}

/* ******* ******* ******* */
size_t MemMgr::blockSize(void const* sizeMemAddr)
{
	return(MemMgrV0GetSize(sizeMemAddr));
}

/* ******* ******* ******* */
void MemMgrSetMaxRecordMember(long long Size)
{
	unsigned long long highBit;

	recordMemoryPool.memoryLimit = Size;

	// calculate the group size
	recordMemoryPool.bytesPerGroup = Size / AGE_GROUPS;

	// enforce a minimum group size
	if (recordMemoryPool.bytesPerGroup < QUAD_CONSTANT(1024))
		recordMemoryPool.bytesPerGroup = QUAD_CONSTANT(1024);

	// find the largest power of two for this hash size
	for (highBit=(QUAD_CONSTANT(0x01) << (sizeof(long long) * 8 - 1)); !(highBit & recordMemoryPool.bytesPerGroup); highBit = highBit >> 1)
	{ }

	if ((recordMemoryPool.bytesPerGroup - highBit) < ((highBit << 1) - recordMemoryPool.bytesPerGroup)) {
		// use truncated power of two
		recordMemoryPool.groupByteMask = ~(highBit - 1);
	} else {
		// use next highest power of two
		recordMemoryPool.groupByteMask = ~((highBit << 1) - 1);
	}
	recordMemoryPool.dualStallLimit = recordMemoryPool.memoryLimit - (1 * recordMemoryPool.bytesPerGroup);
	recordMemoryPool.stallLimit = recordMemoryPool.memoryLimit - (2 * recordMemoryPool.bytesPerGroup);

}

/* ******* ******* ******* */
uint64 MemMgrGetRecordPoolSize(void)
{
	return(atomic64_read(&(recordMemoryPool.activeBytes)));
}

/* ******* ******* ******* */
void MemMgrAnalyze(MemMgrWhat what, InfoTable *infoTable)
{
	switch (what)
		{
		case MemMgrSystemSummary:
			generalMemoryPool.analyze(infoTable, NULL);
			break;

		case MemMgrSystemDetail:
			generalMemoryPool.analyze(NULL, infoTable);
			break;


		case MemMgrRecordSummary:
			recordMemoryPool.analyze(infoTable, NULL);
			break;

		case MemMgrRecordDetail:
			recordMemoryPool.analyze(NULL, infoTable);
			break;
		}
}
#endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 0

#if PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 0
#include <stdlib.h>
typedef struct _mem_header_s {
    size_t BytesUsed;
} mem_header_t;

void *MemMgrV0Allocate(size_t Size, size_t *Received)
{
	void *returnMemAddr;
	size_t Bytes;
	mem_header_t *memHeader;

	// adjust size to include meta data
	Bytes = sizeof(mem_header_t) + Size;

	memHeader = (mem_header_t *)malloc(Bytes);
	if (memHeader != NULL) {
		*Received = Bytes;
		memHeader->BytesUsed = Bytes;
		returnMemAddr = (void *) &(((unsigned char *)memHeader)[sizeof(mem_header_t)]);
	} else {
		*Received = 0;
		returnMemAddr = NULL;
	}
	return(returnMemAddr);
}

size_t MemMgrV0Release(void const* releaseMemAddr)
{
	size_t Bytes;

	if (releaseMemAddr != NULL) {
		mem_header_t *memHeader;

		int offset=sizeof(mem_header_t);
		memHeader = (mem_header_t *) &(((unsigned char *)releaseMemAddr)[-offset]);
		Bytes = memHeader->BytesUsed;
		free(memHeader);
	} else {
		Bytes = 0;
	}
	return(Bytes);
}

size_t MemMgrV0GetSize(void const* sizeMemAddr)
{
	size_t Bytes;

	if (sizeMemAddr != NULL) {
		mem_header_t *memHeader;

		memHeader = (mem_header_t *) &(((unsigned char *)sizeMemAddr)[-sizeof(mem_header_t)]);
		Bytes = memHeader->BytesUsed;
	} else {
		Bytes = 0;
	}
	return(Bytes);
}

#endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 0


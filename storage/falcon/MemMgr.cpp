/* Copyright (C) 2006 MySQL AB, 2008 Sun Microsystems, Inc.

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

#if PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 1
//#warning performance tree: falcon memory manager large/small blocks used.

#ifndef NO_MEM_INLINE
#define NO_MEM_INLINE
#endif // NO_MEM_INLINE

#include <stdio.h>
#include <string.h>
#if defined(__APPLE__) || defined(__FreeBSD__)
#include <stdlib.h>
#else // __APPLE__ || __FreeBSD__
#include <malloc.h>
#endif // __APPLE__ || __FreeBSD__
#include <memory.h>
#include "MemMgr.h"
#include "Sync.h"
#include "Mutex.h"
#include "SQLError.h"
#include "Interlock.h"
#include "Stream.h"
#include "InfoTable.h"
#include "MemControl.h"
#include "RecordVersion.h"

#ifdef HAVE_purify
#ifdef HAVE_CONFIG
#include <config.h> 
#endif // HAVE_CONFIG
#ifdef HAVE_VALGRIND_MEMCHECK_H
#include <valgrind/memcheck.h>
#endif // HAVE_VALGRIND_MEMCHECK_H
#endif // HAVE_purify

#ifndef VALGRIND_MAKE_MEM_UNDEFINED
#define VALGRIND_MAKE_MEM_DEFINED(address, length)
#define VALGRIND_MAKE_MEM_UNDEFINED(address, length)
#endif // VALGRIND_MAKE_MEM_UNDEFINED

#ifdef FALCONDB
#include "Log.h"
#include "LogStream.h"
#endif // FALCONDB

namespace Nfs {

static const size_t guardBytes = sizeof(long); // * 2048;

#ifndef ASSERT
#define ASSERT
#endif // ASSERT

#define INIT_BYTE			0xCC
#define GUARD_BYTE			0xDD
#define DELETE_BYTE			0xEE

#define HEAP_SIZE			2097152
#define FREE_OBJECTS_SIZE	1024
#define FREE_OBJECTS_SHIFT	2
#define MEMORY_UNIT			4
#define BLOCK_LENGTH(size)	ROUNDUP(size,MEMORY_UNIT)
#define DUMMY_LINE			100000
#define CLIENT_HASH_SIZE	101
#define MAX_CLIENTS			1024

const int validateMinutia	= 16;

// Nominal memory limits at startup--final values set during initialization
bool memoryManagerAlive;

static MemControl memControlGeneral;
static MemControl memControlRecord;
uint64 recordPoolAllocCount=0;

// General purpose memory
static MemMgr memoryManager(MemMgrGeneral, defaultRounding, FREE_OBJECTS_SIZE, HEAP_SIZE,&memoryManagerAlive, &memControlGeneral);

// Record data
static MemMgr recordDataManager(MemMgrRecordData, defaultRounding, 2, HEAP_SIZE, NULL, &memControlRecord);

// Record metadata: Record object and RecordVersion object 
static MemMgr recordManager(MemMgrRecord, defaultRounding, sizeof(RecordVersion) + 100, HEAP_SIZE, NULL, &memControlRecord);
static MemMgr recordVersionManager(MemMgrRecordVersion, defaultRounding, sizeof(RecordVersion) + 100, HEAP_SIZE, NULL, &memControlRecord);

#ifdef MEM_DEBUG
static void		*stopAddress;
static FILE		*traceFile;

#undef THIS_FILE
static const char THIS_FILE[]=__FILE__;
#endif // MEM_DEBUG

#define LEAK_VECTOR		100

struct MemLeak {
	const char	*fileName;
	int			line;
	int			count;
	};

struct Client {
	const char	*fileName;
	Client		*collision;
	short		line;
	//short		blocks;
	long		objectsInUse;
	long		objectsDeleted;
	long		spaceInUse;
	long		spaceDeleted;
	};

#ifdef MEM_DEBUG
void* MemMgrPoolAllocate(MemMgr *pool, size_t s, const char *file, int line)
#else // MEM_DEBUG
void* MemMgrPoolAllocate(MemMgr *pool, size_t s)
#endif // MEM_DEBUG
{
	if(!memoryManagerAlive)
		return malloc(s);

#ifdef MEM_DEBUG
	void *object = pool->allocate(s, file, line);
#else // MEM_DEBUG
	void *object = pool->allocate(s);
#endif // MEM_DEBUG

#ifdef MEM_DEBUG
	if (object == stopAddress)
		printf("MemMgrPoolAllocate at %p\n", stopAddress);

	if (traceFile)
		fprintf(traceFile, "a " I64FORMAT " %p\n", (int64)s, object);
#endif // MEM_DEBUG

	return object;
}

#ifdef MEM_DEBUG
void MemMgrPoolRelease (MemMgr *pool, void *object, const char *file, int line)
#else // MEM_DEBUG
void MemMgrPoolRelease (MemMgr *pool, void *object)
#endif // MEM_DEBUG
{
	if (!memoryManagerAlive)
		{
		free(object);
		return;
		}
	/***
	if (object == stopAddress)
		printf ("MemMgrPoolRelease at %p\n", stopAddress);
	***/

#ifdef MEM_DEBUG
	if (traceFile)
		fprintf (traceFile, "r %p\n", object);
#endif // MEM_DEBUG

#ifdef MEM_DEBUG
	pool->release (object, file, line);
#else // MEM_DEBUG
	pool->release (object);
#endif // MEM_DEBUG
}

void MemMgrValidate ()
{
	memoryManager.validate();
	recordDataManager.validate();
	recordManager.validate();
	recordVersionManager.validate();
}

void MemMgrValidate (void *object)
{
	if (object)
		MemMgr::validate(object);
}

void MemMgrAnalyze(int mask, Stream *stream)
{
	//ENTER_CRITICAL_SECTION;
	stream->putSegment ("Memory\n");
	memoryManager.analyze (mask, stream, NULL, NULL);
	stream->putSegment ("Records\n");
	recordDataManager.analyze (mask, stream, NULL, NULL);
	//LEAVE_CRITICAL_SECTION;
}

void MemMgrAnalyze(MemMgrWhat what, InfoTable *infoTable)
{
	switch (what)
		{
		case MemMgrSystemSummary:
			memoryManager.analyze(0, NULL, infoTable, NULL);
			break;

		case MemMgrSystemDetail:
			memoryManager.analyze(0, NULL, NULL, infoTable);
			break;

		case MemMgrRecordSummary:
			recordDataManager.analyze(0, NULL, infoTable, NULL);
			recordManager.analyze(0, NULL, infoTable, NULL);
			recordVersionManager.analyze(0, NULL, infoTable, NULL);
			break;

		case MemMgrRecordDetail:
			recordDataManager.analyze(0, NULL, NULL, infoTable);
			recordManager.analyze(0, NULL, NULL, infoTable);
			recordVersionManager.analyze(0, NULL, NULL, infoTable);
			break;
		}
}

// Set memory limit for the record data pool

void MemMgrSetMaxRecordMember (long long size)
{
	memControlRecord.setMaxSize(MemMgrRecordData, size);
}

uint64 MemMgrGetRecordDataPoolSize(void)
{
	return(recordManager.activeMemory);
}

MemMgr*	MemMgrGetFixedPool (int id)
{
	switch (id)
		{
		case MemMgrGeneral:
			return &memoryManager;

		case MemMgrRecordData:
			return &recordDataManager;

		case MemMgrRecord:
			return &recordManager;

		case MemMgrRecordVersion:
			return &recordVersionManager;
			
		default:
			return NULL;
		}
}

MemControl*	MemMgrGetControl (int id)
{
	switch (id)
		{
		case MemMgrControlGeneral:
			return &memControlGeneral;

		case MemMgrControlRecord:
			return &memControlRecord;

		default:
			return NULL;
		}
}

void MemMgrLogDump()
{
#ifdef FALCONDB
	LogStream stream;
	MemMgrAnalyze (0, &stream);
#endif // FALCONDB
}

MemMgr::MemMgr(int mgrId, size_t rounding, size_t cutoff, size_t minAlloc, bool *alive, MemControl *memCtrl)
				: id(mgrId), roundingSize(rounding), threshold(cutoff),  minAllocation(minAlloc), 
				  memControl(memCtrl), mutex("MemMgr::mutex"), isAlive(alive)
{
	signature		 = defaultSignature;
	activeMemory	 = 0;
	currentMemory	 = 0;
	maxMemory		 = 0;
	blocksAllocated	 = 0;
	blocksActive	 = 0;
	numberBigHunks	 = 0;
	numberSmallHunks = 0;
	bigHunks		 = NULL;
	smallHunks		 = NULL;
	
	if (memControl)
		memControl->addPool(this);
	
	int vecSize = (cutoff + rounding) / rounding;
	int l = vecSize * sizeof (void*);

	freeObjects = (MemBlock**) allocRaw (l);
	memset (freeObjects, 0, l);
	//freeBlocks.nextLarger = freeBlocks.priorSmaller = &freeBlocks;
	//freeBlockTree = NULL;
	junk.larger = junk.smaller = &junk;
	
	if(alive)
		*alive = true;
}

MemMgr::MemMgr(void* arg1, void* arg2) : mutex("MemMgr::mutex")
{
	MemMgr();
}

MemMgr::~MemMgr(void)
{
	releaseRaw (freeObjects);
	freeObjects = NULL;

	for (MemSmallHunk *hunk; (hunk = smallHunks);)
		{
		smallHunks = hunk->nextHunk;
		releaseRaw (hunk);
		}

	for (MemBigHunk *bigHunk; (bigHunk = bigHunks);)
		{
		bigHunks = bigHunk->nextHunk;
		releaseRaw (bigHunk);
		}
	if (isAlive)
		*isAlive = false;
}

MemBlock* MemMgr::alloc(size_t length)
{
	if (length > INT_MAX)
		throw SQLError (RUNTIME_ERROR, "illegal memory allocate for " I64FORMAT " bytes", (int64)length);

	Sync sync (&mutex, "MemMgr::alloc");
	sync.lock(Exclusive);

	// If this is a small block, look for it there

	if (length <= threshold)
		{
		int slot = length / roundingSize;
		MemBlock *block;

		while ( (block = freeObjects [slot]) )
			{
			void *next = block->pool;

			if (COMPARE_EXCHANGE_POINTER(freeObjects + slot, block, next))
				return block;
			}

		// See if some other hunk has unallocated space to use

		MemSmallHunk *hunk;

		for (hunk = smallHunks; hunk; hunk = hunk->nextHunk)
			if (length <= hunk->spaceRemaining)
				{
				MemBlock *block = (MemBlock*) hunk->memory;
				hunk->memory += length;
				hunk->spaceRemaining -= length;
				block->length = -length;

				return block;
				}

		// No good so far.  Time for a new hunk

		hunk = (MemSmallHunk*) allocRaw (minAllocation);
		hunk->length = minAllocation;
		hunk->nextHunk = smallHunks;
		smallHunks = hunk;

		int l = ROUNDUP(sizeof (MemSmallHunk), sizeof (double));
		block = (MemBlock*) ((UCHAR*) hunk + l);
		hunk->spaceRemaining = minAllocation - length - l;
		hunk->memory = (UCHAR*) block + length;
		block->length = -length;
		++numberSmallHunks;

		return block;
		}

	/*
	 *  OK, we've got a "big block" on on hands.  To maximize confusing, the indicated
	 *  length of a free big block is the length of MemHeader plus body, explicitly
	 *  excluding the MemFreeBlock and MemBigHeader fields.

                         [MemHeader::length]

		                <---- MemBlock ---->

		*--------------*----------*---------*
		| MemBigHeader | MemHeader |  Body  |
		*--------------*----------*---------*

		 <---- MemBigObject ----->

		*--------------*----------*---------------*
		| MemBigHeader | MemHeader | MemFreeBlock |
		*--------------*----------*---------------*

		 <--------------- MemFreeBlock ---------->
	 */

	if (length < (OFFSET(MemBlock*, body) + sizeof (MemFreeBlock) - sizeof (MemBigObject)))
		length = (OFFSET(MemBlock*, body) + sizeof (MemFreeBlock) - sizeof (MemBigObject));

	MemFreeBlock *freeBlock = freeBlockTree.findNextLargest(length);

	if (!freeBlock && freeBlockTree.larger)
		freeBlock = freeBlockTree.findNextLargest(length);

	if (freeBlock)
		{
		//freeBlockTree.validate();
		MemBlock *block = (MemBlock*) &freeBlock->memHeader;

		// Compute length (MemHeader + body) for new free block

		int tail = block->length - length;

		// If there isn't room to split off a new free block, allocate the whole thing

		if (tail < (int) sizeof (MemFreeBlock))
			{
			block->pool = this;
			activeMemory += block->length;

			return block;
			}

		// Otherwise, chop up the block

		MemBigObject *newBlock = freeBlock;
		freeBlock = (MemFreeBlock*) ((UCHAR*) block + length);
		freeBlock->memHeader.length = tail - sizeof (MemBigHeader);
		block->length = length;
		block->pool = this;
		activeMemory += length;

		if ( (freeBlock->next = newBlock->next) )
			freeBlock->next->prior = freeBlock;

		newBlock->next = freeBlock;
		freeBlock->prior = newBlock;
		freeBlock->memHeader.pool = NULL;		// indicate block is free
		insert (freeBlock);
		//validateFreeList();

		return block;
		}


	// Didn't find existing space -- allocate new hunk

	int hunkLength = sizeof (MemBigHunk) + sizeof(MemBigHeader) + length;
	int freeSpace = 0;

	// If the hunk size is sufficient below minAllocation, allocate extra space

	if (hunkLength + (int) sizeof(MemBigObject) + threshold < minAllocation)
		{
		hunkLength = minAllocation;
		freeSpace = hunkLength - sizeof(MemBigHunk) - 2 * sizeof(MemBigHeader) - length;
		}

	// Allocate the new hunk

	MemBigHunk *hunk = (MemBigHunk*) allocRaw(hunkLength);
	hunk->nextHunk = bigHunks;
	bigHunks = hunk;
	hunk->length = hunkLength;
	++numberBigHunks;

	// Create the new block

	MemBigObject *newBlock = (MemBigObject*) &hunk->blocks;
	newBlock->prior = NULL;
	newBlock->next = NULL;

	MemBlock *block = (MemBlock*) &newBlock->memHeader;
	block->pool = this;
	block->length = length;
	activeMemory += length;

	// If there is space left over, create a free block

	if (freeSpace)
		{
		freeBlock = (MemFreeBlock*) ((UCHAR*) block + length);
		freeBlock->memHeader.length = freeSpace;
		freeBlock->memHeader.pool = NULL;
		freeBlock->next = NULL;
		freeBlock->prior = newBlock;
		newBlock->next = freeBlock;
		insert (freeBlock);
		}

	//validateFreeList();

	return block;
}

#ifdef MEM_DEBUG
void* MemMgr::allocate(size_t size, const char *file, int line)
#else // MEM_DEBUG
void* MemMgr::allocate(size_t size)
#endif // MEM_DEBUG
{
	size_t length = ROUNDUP(size, roundingSize) + OFFSET(MemBlock*, body) + guardBytes;
	MemBlock *memory;

	ASSERT(signature == defaultSignature);
	length = ROUNDUP(length, sizeof (double));
	memory = alloc (length);
	memory->pool = this;
	

#if defined(MEM_DEBUG)
	memset (&memory->body, INIT_BYTE, size);
	size_t l = ABS(memory->length) - size - OFFSET(MemBlock*,body);
	ASSERT(l >= guardBytes && l < length - size + guardBytes + (int) sizeof (MemFreeBlock));
	memset (&memory->body + size, GUARD_BYTE, l);
#endif // MEM_DEBUG

#ifdef MEM_DEBUG
	memory->fileName = file;
	memory->lineNumber = line;
#endif // MEM_DEBUG

	++blocksAllocated;
	++blocksActive;
	VALGRIND_MAKE_MEM_UNDEFINED(&memory->body, size);

	return &memory->body;
}

#ifdef MEM_DEBUG
void MemMgr::release(void* object, const char *file, int line)
#else // MEM_DEBUG
void MemMgr::release(void* object)
#endif // MEM_DEBUG
{
	if (object)
		{
		MemBlock *block = (MemBlock*) ((UCHAR*) object - OFFSET(MemBlock*, body));

		if (block->pool == NULL)
			{
			free(block);	// releaseRaw(block);

			return;
			}

		block->pool->releaseBlock(block);
		}
}

void MemMgr::releaseBlock(MemBlock *block)
{
	if (!freeObjects)
		return;

	if (block->pool->signature != defaultSignature)
		corrupt("bad block released");

#ifdef MEM_DEBUG
	for (const UCHAR *end = (UCHAR*) block + ABS(block->length), *p = end - guardBytes; p < end;)
		if (*p++ != GUARD_BYTE)
			corrupt ("guard bytes overwritten");
#endif // MEM_DEBUG

	--blocksActive;
	int length = block->length;

	// If length is negative, this is a small block

	if (length < 0)
		{
		VALGRIND_MAKE_MEM_DEFINED(block, -length);
#ifdef MEM_DEBUG
		block->lineNumber = -block->lineNumber;
		memset (&block->body, DELETE_BYTE, -length - OFFSET(MemBlock*, body));
#endif // MEM_DEBUG

		for (int slot = -length / roundingSize;;)
			{
			void *next = freeObjects [slot];
			block->pool = (MemMgr*) next;

			if (COMPARE_EXCHANGE_POINTER(freeObjects + slot, next, block))
				return;
			}
		}

	// OK, this is a large block.  Try recombining with neighbors

	VALGRIND_MAKE_MEM_DEFINED(block, length);

#ifdef MEM_DEBUG
	memset (&block->body, DELETE_BYTE, length - OFFSET(MemBlock*, body));
#endif // MEM_DEBUG

	MemFreeBlock *freeBlock = (MemFreeBlock*) ((UCHAR*) block - sizeof (MemBigHeader));
	Sync sync (&mutex, "MemMgr::release");
	sync.lock(Exclusive);
	//validateFreeList();
	block->pool = NULL;
	activeMemory -= length;

	if (freeBlock->next && !freeBlock->next->memHeader.pool)
		{
		MemFreeBlock *next = (MemFreeBlock*) (freeBlock->next);
		remove (next);
		freeBlock->memHeader.length += next->memHeader.length + sizeof (MemBigHeader);

		if ( (freeBlock->next = next->next) )
			freeBlock->next->prior = freeBlock;

		//validateFreeList();
		}


	if (freeBlock->prior && !freeBlock->prior->memHeader.pool)
		{
		MemFreeBlock *prior = (MemFreeBlock*) (freeBlock->prior);
		remove (prior);
		prior->memHeader.length += freeBlock->memHeader.length + sizeof (MemBigHeader);

		if ( (prior->next = freeBlock->next) )
			prior->next->prior = prior;

		freeBlock = prior;
		//validateFreeList();
		}

	if (freeBlock->prior == NULL && freeBlock->next == NULL)
		{
		for (MemBigHunk **ptr = &bigHunks, *hunk; (hunk = *ptr); ptr = &hunk->nextHunk)
			if (&hunk->blocks == freeBlock)
				{
				*ptr = hunk->nextHunk;
				releaseRaw(hunk);
				return;
				}

		corrupt("can't find big hunk");
		}

	insert (freeBlock);
	//validateFreeList();
}

void MemMgr::corrupt(const char* text)
{
#ifdef FALCONDB
	Log::logBreak ("Memory pool corrupted: %s\n", text);
#endif // FALCONDB

	MemMgrLogDump();
	FATAL("memory is corrupt: %s", text);
}

void* MemMgr::memoryIsExhausted(void)
{
#ifdef FALCONDB
	Log::logBreak ("Memory is exhausted\n");
#endif // FALCONDB

	MemMgrLogDump();
	throw SQLError (OUT_OF_MEMORY_ERROR, "memory is exhausted");
}

void MemMgr::remove(MemFreeBlock* block)
{
	//freeBlockTree.validate();
	//int count = freeBlockTree.count();

	block->remove();

	/***
	freeBlockTree.validate();
	int count2 = freeBlockTree.count();

	if (count - 1 != count2)
		corrupt("bad count");
	***/

	/***
	// If this is junk, chop it out and be done with it

	if (block->memHeader.length < threshold)
		return;

	// If we're a twin, take out of the twin list

	if (!block->nextLarger)
		{
		block->nextTwin->priorTwin = block->priorTwin;
		block->priorTwin->nextTwin = block->nextTwin;
		//validateFreeList();

		return;
		}

	// We're in the primary list.  If we have twin, move him in

	MemFreeBlock *twin = block->nextTwin;

	if (twin != block)
		{
		block->priorTwin->nextTwin = twin;
		twin->priorTwin = block->priorTwin;
		twin->priorSmaller = block->priorSmaller;
		twin->nextLarger = block->nextLarger;
		twin->priorSmaller->nextLarger = twin;
		twin->nextLarger->priorSmaller = twin;
		//validateFreeList();

		return;
		}

	// No twins.  Just take the guy out of the list

	block->priorSmaller->nextLarger = block->nextLarger;
	block->nextLarger->priorSmaller = block->priorSmaller;
	//validateFreeList();
	***/
}

void MemMgr::insert(MemFreeBlock* freeBlock)
{
	//freeBlockTree.validate();
	//int count = freeBlockTree.count();

	freeBlockTree.insert(freeBlock);

	/***
	freeBlockTree.validate();
	int count2 = freeBlockTree.count();

	if (count + 1 != count2)
		corrupt("bad count");
	***/

	/***
	// If this is junk (too small for pool), stick it in junk

	if (freeBlock->memHeader.length < threshold)
		return;

	// Start by finding insertion point

	MemFreeBlock *block;

	for (block = freeBlocks.nextLarger;
		 block != &freeBlocks && freeBlock->memHeader.length >= block->memHeader.length;
		 block = block->nextLarger)
		if (block->memHeader.length == freeBlock->memHeader.length)
			{
			// If this is a "twin" (same size block), hang off block
			freeBlock->nextTwin = block->nextTwin;
			freeBlock->nextTwin->priorTwin = freeBlock;
			freeBlock->priorTwin = block;
			block->nextTwin = freeBlock;
			freeBlock->nextLarger = NULL;
			//validateFreeList();
			return;
			}

	// OK, then, link in after insertion point

	freeBlock->nextLarger = block;
	freeBlock->priorSmaller = block->priorSmaller;
	block->priorSmaller->nextLarger = freeBlock;
	block->priorSmaller = freeBlock;

	freeBlock->nextTwin = freeBlock->priorTwin = freeBlock;
	//validateFreeList();
	***/
}

void* MemMgr::allocRaw(size_t length)
{
	if (memControl && !memControl->poolExtensionCheck(length))
		throw SQLError(OUT_OF_RECORD_MEMORY_ERROR, "record memory is exhausted");

	void *memory = malloc(length);

	if (memory)
		currentMemory += length;
	else
		memoryIsExhausted();

	return memory;
}

void MemMgr::debugStop(void)
{
}

void MemMgr::validateFreeList(void)
{
	int len = 0;
	int count = 0;
	MemFreeBlock *block;

	for (block = freeBlockTree.getFirst(); block; block = block->getNext())
		{
		if (block->memHeader.length <= len)
			corrupt ("bad free list\n");

		len = block->memHeader.length;
		++count;
		int twins = 0;
		MemFreeBlock *twin;
		MemFreeBlock *priorTwin = block;

		for (twin = block->nextTwin; twin != block; priorTwin = twin, twin = twin->nextTwin)
			{
			if (twin->priorTwin != priorTwin)
				corrupt("bad priorTwin pointer");

			++twins;
			}

		for (twin = block->priorTwin; twin != block; twin = twin->priorTwin)
			--twins;

		if (twins)
			corrupt("bad twin list");
		}

	len += 1;

	for (block = freeBlockTree.getFirst(); block; block = block->getNext())
		{
		if (block->memHeader.length >= len)
			corrupt ("bad free list\n");

		len = block->memHeader.length;
		}

}

void MemMgr::validateBigBlock(MemBigObject* block)
{
	MemBigObject *neighbor;

	if ( (neighbor = block->prior) )
		if ((UCHAR*) &neighbor->memHeader + neighbor->memHeader.length != (UCHAR*) block)
			corrupt ("bad neighbors");

	if ( (neighbor = block->next) )
		if ((UCHAR*) &block->memHeader + block->memHeader.length != (UCHAR*) neighbor)
			corrupt ("bad neighbors");
}

void MemMgr::releaseRaw(MemBlock **block) // tbd: clean these up
{
	if (block)
		{
		if (*block)
			currentMemory -= (*block)->length;

		free (block);
		}
}

void MemMgr::releaseRaw(MemSmallHunk *block)
{
	if (block)
		{
		currentMemory -= block->length;
		free (block);
		}
}

void MemMgr::releaseRaw(MemBigHunk *block)
{
	if (block)
		{
		currentMemory -= block->length;
		free (block);
		}
}

void MemMgr::validate()
{

}

void MemMgr::analyze(int mask, Stream *stream, InfoTable *summaryTable, InfoTable *detailTable)
{
#ifdef MEM_DEBUG
	Sync sync (&mutex, "MemMgr::analyze");

	if (summaryTable || detailTable)
		sync.lock(Exclusive);

	Client *hashTable [CLIENT_HASH_SIZE];
	memset (hashTable, 0, sizeof (hashTable));
	UCHAR *memory = (UCHAR*) malloc (sizeof(Client) * MAX_CLIENTS);
	Client *clients = (Client*) memory;
	Client *endClients = clients + MAX_CLIENTS;
	int l = ROUNDUP(sizeof (MemSmallHunk), sizeof (double));
	Client *client;
	Client totals;

	for (MemSmallHunk *smallHunk = smallHunks; smallHunk; smallHunk = smallHunk->nextHunk)
		{
		for (UCHAR *p = (UCHAR*) smallHunk + l; p < smallHunk->memory;)
			{
			MemHeader *object = (MemHeader*) p;
			int length = object->length;

			if (length < 0)
				length = -length;

			const char *file = object->fileName;

			if (!file)
				file = "*unknown*";

			int line = object->lineNumber;

			if (line < 0)
				line = -line;

			int slot = line % CLIENT_HASH_SIZE;

			for (client = hashTable [slot]; client; client = client->collision)
				if (client->fileName == file && client->line == line)
					break;

			if (!client)
				{
				client = clients++;

				if (!client || client >= endClients)
					{
#ifdef FALCONDB
					Log::debugBreak ("MemMgr::analyze: analysis space exhausted");
#endif // FALCONDB
					free (memory);
					return;
					}

				memset (client, 0, sizeof (Client));
				client->fileName = file;
				client->line = line;
				client->collision = hashTable [slot];
				hashTable [slot] = client;
				}

			if (object->lineNumber > 0)
				{
				++client->objectsInUse;
				client->spaceInUse += length;
				}
			else
				{
				++client->objectsDeleted;
				client->spaceDeleted += length;
				}

			MemObject *next = (MemObject*) (p + length);
			p = (UCHAR*) next;
			}
		}

	int64 freeSpace = 0;
	int numberFree = 0;
	int littleSpace = 0;

	for (MemBigHunk *bigHunk = bigHunks; bigHunk; bigHunk = bigHunk->nextHunk)
		for (MemBigObject *bigObject = (MemBigObject*) &bigHunk->blocks; bigObject; bigObject = bigObject->next)
			{
			size_t length = bigObject->memHeader.length;
			if (bigObject->memHeader.pool)
				{
				const char *file = bigObject->memHeader.fileName;

				if (!file)
					file = "*unknown*";

				int line = bigObject->memHeader.lineNumber;
				ASSERT (line >= 0);
				int slot = line % CLIENT_HASH_SIZE;

				for (client = hashTable [slot]; client; client = client->collision)
					if (client->fileName == file && client->line == line)
						break;

				if (!client)
					{
					client = clients++;

					if (client >= endClients)
						{
#ifdef FALCONDB
						Log::debugBreak ("MemMgr::analyze: analysis space exhausted");
#endif // FALCONDB
						free (memory);
						return;
						}

					memset (client, 0, sizeof (Client));
					client->fileName = file;
					client->line = line;
					client->collision = hashTable [slot];
					hashTable [slot] = client;
					}

				++client->objectsInUse;
				client->spaceInUse += length;
				}
			else
				{
				++numberFree;

				if (length < threshold)
					littleSpace += length;
				else
					freeSpace += length;
				}
			}

	if (stream)
		{
		stream->putSegment ("\nModule\tLine\tIn Use\tSpace in Use\tDeleted\tSpace deleted\n");
		memset (&totals, 0, sizeof(totals));

		for (client = (Client*) memory; client < clients; ++client)
			{
			stream->format ("%s\t%d\t%d\t%d\t%d\t%d\n", client->fileName, client->line,
						client->objectsInUse, client->spaceInUse,
						client->objectsDeleted, client->spaceDeleted);
			totals.objectsInUse += client->objectsInUse;
			totals.spaceInUse += client->spaceInUse;
			totals.objectsDeleted += client->objectsDeleted;
			totals.spaceDeleted += client->spaceDeleted;
			}

		stream->format ("Total\t\t%d\t%d\t%d\t%d\n",
						totals.objectsInUse, totals.spaceInUse,
						totals.objectsDeleted, totals.spaceDeleted);
		stream->format ("Number small hunks:\t%d\n", numberSmallHunks);
		stream->format ("Number big hunks:\t%d\n", numberBigHunks);

		if (mask & validateMinutia)
			stream->format ("Free blocks:\t");

		int batch = 0;
		int64 orderedSpace = 0;
		int sizes = 0;

		//for (MemFreeBlock *blk = freeBlocks.nextLarger; blk != &freeBlocks; blk = blk->nextLarger)
		for (MemFreeBlock *blk = freeBlockTree.getFirst(); blk; blk = blk->getNext())
			{
			++sizes;
			int count = 1;

			for (MemFreeBlock *twin = blk->nextTwin; twin != blk; twin = twin->nextTwin)
				++count;

			int length = blk->memHeader.length;
			orderedSpace += length * count;

			if (mask & validateMinutia)
				{
				stream->format ("%d (%d), ", length, count);

				if (++batch > 10)
					{
					stream->putSegment ("\n\t\t");
					batch = 0;
					}
				}
			}

		if (batch)
			stream->putCharacter ('\n');

		stream->format ("Unique sizes: %d\n", sizes);
		stream->format ("Free segments:\t%d\n", numberFree);
		stream->format ("Free space:\t" I64FORMAT "\n", freeSpace);

		if (orderedSpace != freeSpace)
			stream->format ("Memory leak: " I64FORMAT "\n", freeSpace - orderedSpace);
		}

	if (summaryTable)
		{
		int sizes = 0;


		for (MemFreeBlock *blk = freeBlockTree.getFirst(); blk; blk = blk->getNext())
		//for (MemFreeBlock *blk = freeBlocks.nextLarger; blk != &freeBlocks; blk = blk->nextLarger)
			{
			++sizes;
			int count = 1;

			for (MemFreeBlock *twin = blk->nextTwin; twin != blk; twin = twin->nextTwin)
				++count;
			}

		int n = 0;
		summaryTable->putInt64(n++, currentMemory);
		summaryTable->putInt64(n++, freeSpace);
		summaryTable->putInt(n++, numberFree);
		summaryTable->putInt(n++, numberBigHunks);
		summaryTable->putInt(n++, numberSmallHunks);
		summaryTable->putInt(n++, sizes);
		summaryTable->putRecord();
		}

	if (detailTable)
		{
		for (client = (Client*) memory; client < clients; ++client)
			{
			const char *p = strrchr(client->fileName, SEPARATOR);
			int n = 0;
			detailTable->putString(n++, (p) ? p + 1 : client->fileName);
			detailTable->putInt(n++, client->line);
			detailTable->putInt(n++, client->objectsInUse);
			detailTable->putInt(n++, client->spaceInUse);
			detailTable->putInt(n++, client->objectsDeleted);
			detailTable->putInt(n++, client->spaceDeleted);
			detailTable->putRecord();
			}
		}

	free (memory);
#endif // MEM_DEBUG
}

void MemMgr::validateBlock(void *object)
{
#ifdef MEM_DEBUG
	MemBlock *block = (MemBlock*) ((UCHAR*) object - OFFSET(MemBlock*, body));

	for (const UCHAR *end = (UCHAR*) block + ABS(block->length), *p = end - guardBytes; p < end;)
		if (*p++ != GUARD_BYTE)
			corrupt ("guard bytes overwritten");
#endif // MEM_DEBUG
}

void MemMgr::validate(void *object)
{
	if (object)
		{
		MemBlock *block = (MemBlock*) ((UCHAR*) object - OFFSET(MemBlock*, body));
		block->pool->validateBlock(block);
		}
}

void MemMgr::validateBlock(MemBlock *block)
{
	if (block->pool->signature != defaultSignature)
		corrupt("bad block released");

#ifdef MEM_DEBUG
	for (const UCHAR *end = (UCHAR*) block + ABS(block->length), *p = end - guardBytes; p < end;)
		if (*p++ != GUARD_BYTE)
			corrupt ("guard bytes overwritten");
#endif // MEM_DEBUG
}

static int MemMgr::blockSize(void *object)
{
	MemBlock *block = (MemBlock*) ((UCHAR*) object - OFFSET(MemBlock*, body));

	return ABS(block->length);
}

} // namespace Nfs
#endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION --- version 1

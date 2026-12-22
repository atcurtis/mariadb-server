#ifndef _MEMMGR_H_
#define _MEMMGR_H_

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

#if PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 1
#include "Mutex.h"
#include "SyncObject.h"
#include <limits.h>


#ifdef _DEBUG
#  ifndef MEM_DEBUG
#    define MEM_DEBUG
#  endif // MEM_DEBUG
#endif // _DEBUG

namespace Nfs {

void  MemMgrLogDump(void);

static const int defaultRounding = 8;
static const int defaultCutoff = 4096;
static const int defaultAllocation = 65536;
static const int defaultSignature = 12345678;

// Limit of the total memory for the pools within a MemControl group

static const uint64 MaxTotalMemory = 0xffffffffffffffffLL;

class MemMgr;
class Stream;
class InfoTable;
class MemControl;

class MemHeader 
{
public:
	MemMgr		*pool;
	int32		length;
#ifdef MEM_DEBUG
	int32		lineNumber;
	const char	*fileName;
#endif // MEM_DEBUG
};
	
class MemBlock : public MemHeader 
{
public:
	unsigned char	body;
};

class MemBigObject;

class MemBigHeader
{
public:
	MemBigObject	*next;
	MemBigObject	*prior;
};

class MemBigObject : public MemBigHeader
{
public:
	MemHeader		memHeader;
};

#include "MemFreeBlock.h"

class MemSmallHunk 
{
public:
	MemSmallHunk	*nextHunk;
	size_t			length;
	unsigned char	*memory;
	size_t			spaceRemaining;
};
	
class MemBigHunk 
{
public:
	MemBigHunk		*nextHunk;
	size_t			length;
	MemBigHeader	blocks;
};

} // namespace Nfs
#endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION --- version 1

#if PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 0
#include "atomicfast.h"
namespace Nfs {
void *MemMgrV0Allocate(void *Pool, size_t Size, size_t *Received);
size_t MemMgrV0Release(void *Pool, const void * releaseMemAddr);
size_t MemMgrV0GetSize(void const* sizeMemAddr);
class InfoTable;
} // namespace Nfs
#endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION --- version 0

namespace Nfs {

class MemMgr
{
public:
	MemMgr(void* arg1, void* arg2);
	virtual ~MemMgr(void);

	int				id;
	int				signature;	

public:
#ifdef MEM_DEBUG
	void*		allocate(size_t size, const char *file, int line);
	void		release(void* object, const char *file, int line);
#else // MEM_DEBUG
	void*		allocate(size_t size);
	void		release(void* object);
#endif // MEM_DEBUG

#if PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION == 1
public:
	MemMgr(	int mgrId = MemMgrPoolDefault,
			size_t rounding = defaultRounding,
			size_t cutoff = defaultCutoff, 
			size_t minAllocation = defaultAllocation,
			bool *alive = NULL,
			MemControl *memCtrl = NULL);
	
	MemMgr(size_t rounding=defaultRounding, size_t cutoff=defaultCutoff, 
		size_t minAllocation=defaultAllocation, bool *alive = NULL);
	static int		blockSize(void *object);
	uint64			currentMemory;
	uint64			activeMemory;
	MemControl		*memControl;
private:
	bool			*isAlive;
	size_t			roundingSize;
	size_t			threshold;
	size_t			minAllocation;
	size_t			headerSize;
	size_t			numberSmallHunks;
	size_t			numberBigHunks;
	MemBlock		**freeObjects;
	MemBigHunk		*bigHunks;
	MemSmallHunk	*smallHunks;
	MemFreeBlock	freeBlockTree;
	MemFreeBlock	junk;
	Mutex			mutex;		// Win32 critical regions are faster than SyncObject
	//int64			currentMemory;
	//uint64			activeMemory;
	//uint64			maxMemory;
	int				blocksAllocated;
	int				blocksActive;

protected:
	MemBlock*	alloc(size_t size);
	static void	corrupt(const char* text);
	
public:
	void		releaseBlock(MemBlock *block);
	void		validateBlock(MemBlock *block);
	void		analyze (int mask, Stream *stream, InfoTable *summaryTable, InfoTable *detailTable);
	void		validate();
	void		remove(MemFreeBlock* block);
	void		insert(MemFreeBlock* block);
	void		debugStop(void);
	void		validateFreeList(void);
	void		validateBigBlock(MemBigObject* block);
	void*		allocRaw(size_t length);
	void		releaseRaw(MemBlock **block);
	void		releaseRaw(MemSmallHunk *block);
	void		releaseRaw(MemBigHunk *block);

	virtual void*	memoryIsExhausted(void);
	
	static void		validate(void *object);
	static void		validateBlock (void *object);
#else // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION --- version 1
public:
	MemMgr(void);
	static size_t blockSize(void const* sizeMemAddr);
	void	analyze(InfoTable *summaryTable, InfoTable *detailTable);
	uint64				memoryLimit;
	uint64				dualStallLimit;
	uint64				stallLimit;
	atomicfast_t		stallCount;
	uint64				groupByteMask;
	uint64				bytesPerGroup;
	atomicfast_t		activeBytes;
	atomicfast_t		totalAllocBytes;
#if PERFORMANCE_TREE_MEMORY_ALLOCATOR_STATS > 0
#  if PERFORMANCE_TREE_MEMORY_ALLOCATOR_STATS == 1
#    define stats_type uint64
#  else // PERFORMANCE_TREE_MEMORY_ALLOCATOR_STATS == 1
#    define stats_type atomicfast_t
#  endif // PERFORMANCE_TREE_MEMORY_ALLOCATOR_STATS == 1
	stats_type			allocCount;
	stats_type			deAllocCount;
	stats_type			missedAllocCount;
	stats_type			missedDeAllocCount;
	stats_type			largeBypassAllocCount;
#endif // PERFORMANCE_TREE_MEMORY_ALLOCATOR_STATS > 0
#endif // PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION --- version 1
};

} // namespace Nfs
#endif // _MEMMGR_H_

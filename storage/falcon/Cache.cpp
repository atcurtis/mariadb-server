/* Copyright (C) 2006 MySQL AB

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

// Cache.cpp: implementation of the Cache class.
//
//////////////////////////////////////////////////////////////////////

#include <memory.h>
#include <stdio.h>
// mlock REQUIRES a privileged account
//#define PERFORMANCE_TREE_PAGE_CACHE_USE_MLOCK
//#define PERFORMANCE_TREE_PAGE_CACHE_MLOCK_FAILURE_IGNORES_PAGE_GROWTH
#ifdef PERFORMANCE_TREE_PAGE_CACHE_USE_MLOCK
#include <sys/mman.h>
#endif // PERFORMANCE_TREE_PAGE_CACHE_USE_MLOCK
#include "Engine.h"
#include "Cache.h"
#include "BDB.h"
#include "Dbb.h"
#include "Page.h"
#include "IndexPage.h"
#include "PageInventoryPage.h"
#include "Sync.h"
#include "Log.h"
#include "LogLock.h"
#include "Stream.h"
#include "PageWriter.h"
#include "SQLError.h"
#include "Thread.h"
#include "Threads.h"
#include "DatabaseCopy.h"
#include "Database.h"
#include "Bitmap.h"
#include "Priority.h"

#define PARAMETER_UINT(_name, _text, _min, _default, _max, _flags, _update_function) \
	extern uint falcon_##_name;
#define PARAMETER_BOOL(_name, _text, _default, _flags, _update_function) \
	extern char falcon_##_name;
#include "StorageParameters.h"
#undef PARAMETER_UINT
#undef PARAMETER_BOOL
extern uint falcon_io_threads;

//#define STOP_PAGE		15380
//#define CACHE_TRACE_FILE	"cache.trace"
//#define CACHE_TRACE_FILE	"/tmp/cache.trace"

#ifdef CACHE_TRACE_FILE
static FILE			*traceFile;
#endif // CACHE_TRACE_FILE

#define NUM_HASH_COLLISIONS	(8)
static int64 cacheHunkSize		= 128 * 1024 * 1024;
static const int	ASYNC_BUFFER_SIZE	= 1024 * 1024;
//#define DISK_BUFFER_ALIGNMENT			512
#define DISK_BUFFER_ALIGNMENT			4096
#ifdef _DEBUG
#undef THIS_FILE
static const char THIS_FILE[]=__FILE__;
#endif

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

Cache::Cache(Database *db, int64 pageSizeIn, int64 cacheSizeIn)
{
	unsigned int highBit, hashSize;

	openTraceFile();
	database = db;
	shuttingDown = false;
	panicShutdown = false;
	pageSize = pageSizeIn;

	// calculate the number of pages
	maxBdbs = (int)(cacheSizeIn / pageSize);

	// enforce a minimum number of pages
	if (maxBdbs < 32)
		maxBdbs = 32;

	// calculate the hash table size
	hashSize = maxBdbs / NUM_HASH_COLLISIONS; // this should allow NUM_COLLISIONS per hash bucket on average

	// enforce a minimum hash size
	if (hashSize < 16)
		hashSize = 16;

	// find the largest power of two for this hash size
	for (highBit=(0x01 << (sizeof(unsigned int) * 8 - 1)); !(highBit & (unsigned int)hashSize); highBit= highBit >> 1)
		{ }

	// if there are more than 1024 buckets then we ignore the LSB(s)
	// else lets shift up
	if (highBit >= 0x00000400)
	{
		// use truncated power of two
		hashSize = highBit;
	}
	else
	{
		// use next highest power of two
		hashSize = highBit << 1;
	}
	hashMask = hashSize - 1;

#ifdef CACHE_TRACE_FILE
fprintf(traceFile, "Cache::Cache(%p,%d,%d,%d)\n",db,pageSz,cacheSizeIn);
fprintf(traceFile, "Cache::Cache hashSize=%d (%x) hashMask=%d (%x)\n",
	hashSize,hashSize,hashMask,hashMask);
#endif // CACHE_TRACE_FILE
	upperFraction = 0;
	bufferAge = 0;
	firstDirty = NULL;
	lastDirty = NULL;
	pageWriter = NULL;
// TODO: merge hashTable and syncHashTable to one structure for better Memory Cache Line Effectivity
	hashTable = new Bdb* [hashSize];
	memset (hashTable, 0, sizeof (Bdb*) * hashSize);
#ifdef DEBUG_SYNC_HASH_TABLE_SIZE
    syncHashTable = new SyncObject [DEBUG_SYNC_HASH_TABLE_SIZE];
	for (int loop = 0; loop < DEBUG_SYNC_HASH_TABLE_SIZE; loop ++)
		syncHashTable[loop].setName("Cache::syncHashTable");

#else /* DEBUG_SYNC_HASH_TABLE_SIZE */
    syncHashTable = new SyncObject [hashSize];
	for (unsigned int loop = 0; loop < hashSize; loop ++)
		{
		char tmpName[128];
		snprintf(tmpName,120,"Cache::syncHashTable[%d]",loop);
		syncHashTable[loop].setName(tmpName);
		}
#endif /* DEBUG_SYNC_HASH_TABLE_SIZE */

	uint64 hunks = ((uint64) pageSize * maxBdbs + cacheHunkSize - 1) / cacheHunkSize;
	maxHunks = (int) hunks;
	curHunks = 0;
	bufferHunks = new char* [maxHunks];
	memset(bufferHunks, 0, maxHunks * sizeof(char*));
	syncObject.setName("Cache::syncObject");
	syncFlush.setName("Cache::syncFlush");
	syncDirty.setName("Cache::syncDirty");
	syncThreads.setName("Cache::syncThreads");
	syncWait.setName("Cache::syncWait"); // this lock is really an event notification
#if PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1 && PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0
	syncWait.ignoreThreadTracking();
#endif // PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1 && PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0
	bufferQueue.syncObject.setName("Cache::bufferQueue.syncObject");

	flushBitmap = new Bitmap;
	numberIoThreads = falcon_io_threads;
	ioThreads = new Thread*[numberIoThreads];
	memset(ioThreads, 0, numberIoThreads * sizeof(ioThreads[0]));
	recovering = false;
	flushing = false;

	// non-protected access to bdbs,curBdbs is OK during initialization
	curBdbs = 0;
	bdbs = new Bdb [maxBdbs];
	for (int n = 0; n < maxBdbs; n++) {
		Bdb *bdbToAdd;
		bdbToAdd = &(bdbs[n]);
		bdbToAdd->cache = this;
	}

#ifdef PERFORMANCE_TREE_PAGE_CACHE_ALLOC_ALL_BDBS_AT_STARTUP
	while (curBdbs < maxBdbs) {
		if (allocMoreBuffers(curBdbs + (maxBdbs / 8)) == 0) {
			break;
		}
	}
#else // PERFORMANCE_TREE_PAGE_CACHE_ALLOC_ALL_BDBS_AT_STARTUP
	allocMoreBuffers(curBdbs + (maxBdbs / 8));
#endif // PERFORMANCE_TREE_PAGE_CACHE_ALLOC_ALL_BDBS_AT_STARTUP

	validateCache();

	startThreads();
}

Cache::~Cache()
{

	closeTraceFile();

	delete [] hashTable;
	delete [] syncHashTable;
	delete [] bdbs;
	delete [] ioThreads;
	delete flushBitmap;

	if (bufferHunks)
		{
		for (int n = 0; n < curHunks; ++n)
			if (bufferHunks[n] != NULL)
				{
				delete [] bufferHunks[n];
				bufferHunks[n] = NULL;
				}

		delete[] bufferHunks;
		}
}

int Cache::evictAllPages(void)
{
	Sync bufferQueueLock (&bufferQueue.syncObject, "Cache::evictAllPages");
	unsigned int stillActive=0;
	Bdb *bdb;

	flush(QUAD_CONSTANT(0x1968196819681968));
	flushWait();
	// walk all bdbs... evicting if not in use
	bufferQueueLock.lock (Exclusive);
	for (bdb = bufferQueue.last; bdb ; bdb = bdb->prior)
		{
		if (bdb->pageNumber >= 0)
			{
			if (bdb->useCount == 0)
				{
				int	slotRemove = PAGENUM_2_SLOT(bdb->pageNumber);
				Sync lockHashRemove (&syncHashTable[PAGENUM_2_LOCK_INDEX(bdb->pageNumber, slotRemove)], "Cache::evictAllPages");
				lockHashRemove.lock(Exclusive);

				if (bdb->useCount == 0)
					{
					if (bdb->isDirty)
						writePage (bdb, WRITE_TYPE_REUSE);

					// remove it
					hashTableRemove(bdb, slotRemove);
					// set page number and type to invalid
					bdb->setPageHeader(-1, -1);
					bdb->dbb = NULL;
					}
					else
					{
					// we lost a race
					stillActive ++;
					Log::log(LogMysqlInfo, "PageCache::evictAllPages(): Page %d busy\n", bdb->pageNumber);
					}
				}
				else
				{
					stillActive ++;
				}
			}
		} // for all of the LRU
	return(stillActive);
}

int Cache::getNumberBuffers(void)
{
	return(curBdbs);
}

int Cache::allocMoreBuffers(int curBdbsDesired)
{
	int64 bdbsPerHunk, bdbsThisHunk, bytesThisHunk;
	int createCount=0;
	char *rawBufferStart, *rawBufferEnd, *nextBuffer;
	Bdb *bdbToAdd;
	Sync bufferQueueLock (&bufferQueue.syncObject, "Cache::allocMoreBuffers");

	bdbsPerHunk = (int) (cacheHunkSize / pageSize);

	bufferQueueLock.lock (Exclusive);
	if (curBdbsDesired > maxBdbs) {
		curBdbsDesired = maxBdbs;
	}
	while (curBdbs < curBdbsDesired) {
		if (curHunks >= maxHunks)
			break;
		if ((curBdbs + bdbsPerHunk) < maxBdbs) {
			bdbsThisHunk = bdbsPerHunk;
		} else {
			bdbsThisHunk = maxBdbs - curBdbs;
		}

		bytesThisHunk = (pageSize * bdbsThisHunk) + DISK_BUFFER_ALIGNMENT;
		try {
			// get a buffer that we can align
			rawBufferStart = new char[(unsigned int)bytesThisHunk];
#ifdef PERFORMANCE_TREE_PAGE_CACHE_USE_MLOCK
			// this REQUIRES a privileged account
			int sysRetVal;
			sysRetVal = mlock((char *) rawBufferStart, bytesThisHunk);
#ifdef PERFORMANCE_TREE_PAGE_CACHE_MLOCK_FAILURE_IGNORES_PAGE_GROWTH
			if (sysRetVal != 0) {
				delete rawBufferStart;
				maxBdbs = curBdbs;
				bufferQueueLock.unlock();
				return(createCount);
			}
#endif // PERFORMANCE_TREE_PAGE_CACHE_MLOCK_FAILURE_IGNORES_PAGE_GROWTH
#endif // PERFORMANCE_TREE_PAGE_CACHE_USE_MLOCK
		} catch(...) {
			if (curBdbs == 0) {
				cacheHunkSize /= 2;
				if (cacheHunkSize > pageSize)
					continue;
			}
			maxBdbs = curBdbs;
			// not enough memory. so we'll lock our page cache at the current size
			bufferQueueLock.unlock();
			return(createCount);
		}
		rawBufferEnd = rawBufferStart + bytesThisHunk;

		// store this buffer so we can delete it later
		bufferHunks[curHunks] = rawBufferStart;
		curHunks ++;

		// align the buffer for faster DMA
		nextBuffer = (char *)((uint64)rawBufferStart & (~(DISK_BUFFER_ALIGNMENT - 1)));

		if (nextBuffer < rawBufferStart)
			nextBuffer += DISK_BUFFER_ALIGNMENT;

		while ((nextBuffer + pageSize) < rawBufferEnd) {
			if (curBdbs < maxBdbs) {
				bdbToAdd = &(bdbs[curBdbs]);
				curBdbs ++;
				createCount ++;
				bdbToAdd->buffer = (Page*) nextBuffer;
				nextBuffer += pageSize;
				// put this bdb in the list
				bufferQueue.append(bdbToAdd);
			} else {
				break;
			}
		}
		upperFraction = curBdbs / 4;
	} // while not at desired limit yet
	bufferQueueLock.unlock();
	return(createCount);
}

void Cache::hashTableAdd(Bdb *bdbAddMe, int slot)
{
	bdbAddMe->hash = hashTable[slot];
	hashTable[slot] = bdbAddMe;
}

void Cache::hashTableRemove(Bdb *bdbRemoveMe, int slot)
{
	Bdb *prev, *curr;

	prev=NULL;
	curr=hashTable[slot];

	while (curr != NULL) {
		if (curr == bdbRemoveMe) {
			if (prev == NULL) {
				hashTable[slot] = hashTable[slot]->hash;
			} else {
				prev->hash = curr->hash;
			}
			curr->hash = NULL;
			break;
		}
		prev = curr;
		curr = curr->hash;
	}
}

void Cache::moveToHead(Bdb * bdb)
{
	// If buffer has moved out of the upper "fraction" of the LRU queue, move it back up
	// non-protected access to age is harmless since it is fuzzy anyway
	if (bdb->age < bufferAge - (uint64) upperFraction)
		{
		Sync bufferQueueLock (&bufferQueue.syncObject, "Cache::moveToHead");

		bufferQueueLock.lock (Exclusive);
		bdb->age = bufferAge++;
		bufferQueue.remove(bdb);
		bufferQueue.prepend(bdb);
		//validateUnique (bdb);
		}
}

void Cache::moveToHeadAlreadyLocked(Bdb * bdb)
{
	bdb->age = bufferAge++;
	bufferQueue.remove(bdb);
	bufferQueue.prepend(bdb);
}

void Cache::moveToTail(Bdb * bdb)
{
	Sync bufferQueueLock (&bufferQueue.syncObject, "Cache::moveToTail");

	bufferQueueLock.lock (Exclusive);
	bufferQueue.remove(bdb);
	bufferQueue.append(bdb);
}

void Cache::moveToTailAlreadyLocked(Bdb * bdb)
{
	bufferQueue.remove(bdb);
	bufferQueue.append(bdb);
}

Bdb* Cache::probePage(Dbb *dbb, int32 pageNumber)
{
	ASSERT (pageNumber >= 0);
	Bdb *bdb;

	/* If we already have a buffer for this, we're done */
	bdb = lockFindBdbIncrementUseCount(dbb, pageNumber);
	if (bdb)
		{
		if (bdb->buffer->pageType == PAGE_free)
			{
			bdb->decrementUseCount(REL_HISTORY);

			return NULL;
			}

		bdb->addRef(Shared  COMMA_ADD_HISTORY);
		bdb->decrementUseCount(REL_HISTORY);

		return bdb;
		}

	return NULL;
}

Bdb* Cache::findBdb(Dbb* dbb, int32 pageNumber, int slot)
{
	for (Bdb *bdb = hashTable [slot]; bdb; bdb = bdb->hash)
		{
		if (bdb->pageNumber == pageNumber && bdb->dbb == dbb)
			{
			return bdb;
			}
		}

	return NULL;
}

Bdb* Cache::findBdb(Dbb* dbb, int32 pageNumber)
{
	return (findBdb(dbb, pageNumber, PAGENUM_2_SLOT(pageNumber)));
}

Bdb* Cache::lockFindBdbIncrementUseCount(Dbb* dbb, int32 pageNumber)
{
	int slot = PAGENUM_2_SLOT(pageNumber);
	Sync lockHash (&syncHashTable[PAGENUM_2_LOCK_INDEX(pageNumber, slot)], "Cache::lockFindBdbIncrementUseCount");
	lockHash.lock (Shared);
	Bdb *bdb;

	bdb = findBdb(dbb, pageNumber, slot);
	if (bdb != NULL)
		bdb->incrementUseCount(ADD_HISTORY);

	return bdb;
}

Bdb* Cache::lockFindBdbForWriteIncrementUseCount(int32 pageNumber, int slot)
{
	Sync lockHash (&syncHashTable[PAGENUM_2_LOCK_INDEX(pageNumber, slot)], "Cache::lockFindBdbForWriteIncrementUseCount");
	lockHash.lock (Shared);

	for (Bdb *bdb = hashTable [slot]; bdb; bdb = bdb->hash)
		if (bdb->pageNumber == pageNumber && bdb->flushIt && bdb->isDirty)
		{
			bdb->incrementUseCount(ADD_HISTORY);
			return bdb;
		}

	return NULL;
}

Bdb* Cache::fetchPage(Dbb *dbb, int32 pageNumber, PageType pageType, LockType lockType)
{
#ifdef PERFORMANCE_TREE_THREAD_IMPLEMENT_MARKING
	if (panicShutdown)
		{
		Thread *thread = Thread::getThread("Cache::fetchPage");

		if (thread->pageMarks == 0)
			throw SQLError(RUNTIME_ERROR, "Emergency shut is underway");
		}
#endif // PERFORMANCE_TREE_THREAD_IMPLEMENT_MARKING

#ifdef STOP_PAGE
		if (pageNumber == STOP_PAGE)
 			Log::debug("fetching page %d/%d\n", pageNumber, dbb->tableSpaceId);
#endif

	ASSERT (pageNumber >= 0);

	if (recovering && pageType != PAGE_inventory &&
		!PageInventoryPage::isPageInUse (dbb, pageNumber))
		{
		Log::debug ("During recovery, fetched page %d tablespace %d type %d marked free in PIP\n",
			pageNumber, dbb->tableSpaceId, pageType);
		PageInventoryPage::markPageInUse(dbb, pageNumber, 0);
		}

	Bdb *bdb;

	/* If we already have a buffer for this, we're done */
	bdb = lockFindBdbIncrementUseCount(dbb, pageNumber);
	if (!bdb)
		{
		// getFreeBuffer() locks a hash bucket to remove the candidate bdb
		// if we locked our hash bucket before the call then we could have
		// a deadlock
		// thus we get the free buffer before we lock the hash bucket we will
		// be inserting into.  This avoids a dead lock but generates a race
		// we take care of the race by reversing the getFreeBuffer() work
		// when we lose the race
		Bdb *bdbAvailable;
		int slot = PAGENUM_2_SLOT(pageNumber);
		Sync lockHash (&syncHashTable[PAGENUM_2_LOCK_INDEX(pageNumber, slot)], "Cache::fetchPage");

		bdbAvailable = getFreeBuffer();
		/* assume we'll be inserting this new BDB.  Set new page number. */
		bdbAvailable->setPageHeader(pageType, pageNumber);
		bdbAvailable->dbb = dbb;

		lockHash.lock(Exclusive);
		bdb = findBdb(dbb, pageNumber, slot);
		if (bdb == NULL)
			{
			// we won the race so lets use the free bdb
			// relink into hash table
			hashTableAdd(bdbAvailable, slot);
			lockHash.unlock();

			bdb = bdbAvailable;
#ifdef STOP_PAGE
			if (bdb->pageNumber == STOP_PAGE)
				Log::debug("reading page %d/%d\n", bdb->pageNumber, dbb->tableSpaceId);
#endif

			dbb->readPage(bdb);

#ifdef HAVE_PAGE_NUMBER
			ASSERT(bdb->buffer->pageNumber == pageNumber);
#endif
			if (Exclusive != lockType)
				bdb->downGrade(lockType);

			}
		else
			{
			//syncObject.validateExclusive("Cache::fetchPage (retry)");
			bdb->incrementUseCount(ADD_HISTORY);
			lockHash.unlock();
			bdb->addRef(lockType  COMMA_ADD_HISTORY);
			bdb->decrementUseCount(REL_HISTORY);
			moveToHead(bdb);

			// lost a race.  put our available back to useable
			// side effect, bdbAvailable will have to age again before we re-use it.
			bdbAvailable->hash = NULL;
			bdbAvailable->setPageHeader(PAGE_any, -1);
			bdbAvailable->dbb = NULL;
			moveToTail(bdbAvailable);
			bdbAvailable->release(REL_HISTORY);
			}
		}
	else
		{
		bdb->addRef(lockType  COMMA_ADD_HISTORY);
		bdb->decrementUseCount(REL_HISTORY);
		moveToHead(bdb);
		}

	Page *page = bdb->buffer;

	/***
	if (page->checksum != (short) pageNumber)
		FATAL ("page %d wrong page number, got %d\n",
				 bdb->pageNumber, page->checksum);
	***/

	if (pageType != PAGE_any && page->pageType != pageType)
		{
		/*** future code
		bdb->release(REL_HISTORY);
		throw SQLError (DATABASE_CORRUPTION, "page %d wrong page type, expected %d got %d\n",
						pageNumber, pageType, page->pageType);
		***/
		FATAL ("page %d/%d wrong page type, expected %d got %d\n",
				 bdb->pageNumber, dbb->tableSpaceId, pageType, page->pageType);
		}

	ASSERT (bdb->pageNumber == pageNumber);
	ASSERT (bdb->dbb == dbb);
	ASSERT (bdb->useCount > 0);

	return bdb;
}

Bdb* Cache::fakePage(Dbb *dbb, int32 pageNumber, PageType pageType, TransId transId)
{
	Bdb *bdb;

#ifdef STOP_PAGE
	if (pageNumber == STOP_PAGE)
		Log::debug("faking page %d/%d\n",pageNumber, dbb->tableSpaceId);
#endif

	/* If we already have a buffer for this, we're done */
	bdb = lockFindBdbIncrementUseCount(dbb, pageNumber);
	if (!bdb)
		{
		// getFreeBuffer() locks a hash bucket to remove the candidate bdb
		// if we locked our hash bucket before the call then we could have
		// a deadlock
		// thus we get the free buffer before we lock the hash bucket we will
		// be inserting into.  This avoids a dead lock but generates a race
		// we take care of the race by reversing the getFreeBuffer() work
		// when we lose the race
		Bdb *bdbAvailable;
		int slot = PAGENUM_2_SLOT(pageNumber);
		Sync lockHash (&syncHashTable[PAGENUM_2_LOCK_INDEX(pageNumber, slot)], "Cache::fetchPage");

		bdbAvailable = getFreeBuffer();
		/* assume we'll be inserting this new BDB.  Set new page number. */
		bdbAvailable->setPageHeader(pageType, pageNumber);
		bdbAvailable->dbb = dbb;

		lockHash.lock(Exclusive);
		bdb = findBdb(dbb, pageNumber, slot);
		if (bdb == NULL)
			{
			// we won the race so lets use the free bdb
			// relink into hash table
			hashTableAdd(bdbAvailable, slot);
			lockHash.unlock();

			bdb = bdbAvailable;
			}
		else
			{
			//syncObject.validateExclusive("Cache::fetchPage (retry)");
			bdb->incrementUseCount(ADD_HISTORY);
			lockHash.unlock();
			bdb->addRef(Exclusive  COMMA_ADD_HISTORY);
			bdb->decrementUseCount(REL_HISTORY);
			moveToHead(bdb);

			// lost a race.  put our available back to useable
			// side effect, bdbAvailable will have to age again before we re-use it.
			bdbAvailable->hash = NULL;
			bdbAvailable->setPageHeader(PAGE_any, -1);
			bdbAvailable->dbb = NULL;
			moveToTail(bdbAvailable);
			bdbAvailable->release(REL_HISTORY);
			}
		}
	else
		{
		bdb->addRef(Exclusive  COMMA_ADD_HISTORY);
		bdb->decrementUseCount(REL_HISTORY);
		moveToHead(bdb);
		}

	if (!dbb->isReadOnly)
		bdb->mark(transId);

	memset(bdb->buffer, 0, (size_t)pageSize);
	bdb->setPageHeader(pageType, pageNumber);

	return bdb;
}

void Cache::updateFlushBitmap(void)
{
	Sync dirtyLock(&syncDirty, "Cache::updateFlushBitmap");
	dirtyLock.lock(Shared);
	flushPages = 0;
	for (Bdb *bdb = firstDirty; bdb; bdb = bdb->nextDirty)
		{
		bdb->flushIt = true;
		flushBitmap->set(bdb->pageNumber);
		++flushPages;
		}
	dirtyLock.unlock();
}

void Cache::flush(int64 arg)
{
	Sync flushLock(&syncFlush, "Cache::flush(1)");

	flushLock.lock(Exclusive);

	if (flushing || shuttingDown)
		return;
	flushing = true;
	flushStart = database->timestamp;
	flushArg = arg;
	physicalWrites = 0;

	syncWait.lock(NULL, Shared); // this lock is really an event notification
	//Log::debug(%d: "Initiating flush\n", dbb->deltaTime);

	updateFlushBitmap();
	flushLock.unlock();

	for (int n = 0; n < numberIoThreads; ++n)
		if (ioThreads[n])
			ioThreads[n]->wake();

	analyzeFlush();
}

Bdb* Cache::getFreeBuffer(void)
{
	Sync bufferQueueLock (&bufferQueue.syncObject, "Cache::getFreeBuffer");
	unsigned int count;
	Bdb *bdb, *bdbPrior;

	if (curBdbs < maxBdbs)
		// peeking at the last element in the buffer queue WithOUT a lock
		if (bufferQueue.last->pageNumber != -1)
			allocMoreBuffers(curBdbs + (maxBdbs / 32));

	// Find a candidate BDB.
	for (;;)
		{
		bufferQueueLock.lock (Exclusive);
		// find a candidate that is NOT in use and NOT dirty and in the tail fraction of the LRU
		for (count = 0, bdb = bufferQueue.last; bdb ; count++)
			{
			bdbPrior = bdb->prior; // save this as we may move this bdb to a different list or the front of this list
			if (count >= upperFraction)
				{
				bdb = NULL;
				break;
				}

			if (bdb->useCount == 0)
				{
				if (!bdb->isDirty)
					{
					bdb->incrementUseCount(REL_HISTORY);
					moveToHeadAlreadyLocked(bdb);
					break;
					}
				}
			else
				{
				// get this one out of the way so we don't search it every time
				moveToHeadAlreadyLocked(bdb);
#ifdef CHECK_STALLED_BDB
				bdb->stallCount++;
				if ((bdb->stallCount & 0x03) == 0x03)
					{
					Log::debug("Page %d is in use and aged %d times\n",
							   bdb->pageNumber, bdb->stallCount);
					}
#endif // CHECK_STALLED_BDB
				}
				bdb = bdbPrior;
			} // for a fraction of the LRU
		if (!bdb)
			{
			// find a candidate that is NOT in use, could be dirty
			for (bdb = bufferQueue.last; bdb; bdb = bdb->prior)
				if (bdb->useCount == 0)
					{
					bdb->incrementUseCount(REL_HISTORY);
					moveToHeadAlreadyLocked(bdb);
					break;
					}
			}

		bufferQueueLock.unlock();

		if (!bdb)
			throw SQLError(RUNTIME_ERROR, "buffer pool is exhausted\n");

		if (bdb->pageNumber >= 0)
			{
			int	slotRemove = PAGENUM_2_SLOT(bdb->pageNumber);
			Sync lockHashRemove (&syncHashTable[PAGENUM_2_LOCK_INDEX(bdb->pageNumber, slotRemove)], "Cache::getFreeBuffer");
			lockHashRemove.lock(Exclusive);

			if (bdb->useCount != 1)
				{
				// we lost a race try again
				bdb->decrementUseCount(REL_HISTORY);
				lockHashRemove.unlock();
				continue;
				}

			if (bdb->isDirty)
				writePage (bdb, WRITE_TYPE_REUSE);

			hashTableRemove(bdb, slotRemove);
			}

		break;
		}
#ifdef CHECK_STALLED_BDB
	bdb->stallCount = 0;
#endif // CHECK_STALLED_BDB

#ifdef COLLECT_BDB_HISTORY
	bdb->initHistory();
#endif
	bdb->addRef (Exclusive  COMMA_ADD_HISTORY);
	bdb->decrementUseCount(REL_HISTORY);

	return bdb;
}

void Cache::validate()
{
	//Sync bufferQueueLock (&bufferQueue.syncObject, "Cache::validate");

	//bufferQueueLock.lock (Shared);
	// non-protected access to bufferQueue is DANGEROUS...
	for (Bdb *bdb = bufferQueue.last; bdb; bdb = bdb->prior)
		{
		//IndexPage *page = (IndexPage*) bdb->buffer;
		ASSERT (bdb->useCount == 0);
		}
}

void Cache::markDirty(Bdb *bdb)
{
	Sync dirtyLock (&syncDirty, "Cache::markDirty");
	dirtyLock.lock (Exclusive);
	bdb->nextDirty = NULL;
	bdb->priorDirty = lastDirty;

	if (lastDirty)
		lastDirty->nextDirty = bdb;
	else
		firstDirty = bdb;

	lastDirty = bdb;
	//validateUnique (bdb);
}

void Cache::markClean(Bdb *bdb)
{
	Sync dirtyLock (&syncDirty, "Cache::markClean");
	dirtyLock.lock (Exclusive);

	/***
	if (bdb->flushIt)
		Log::debug(" Cleaning page %d in %s marked for flush\n", bdb->pageNumber, (const char*) bdb->dbb->fileName);
	***/

	bdb->flushIt = false;

	if (bdb == lastDirty)
		lastDirty = bdb->priorDirty;

	if (bdb->priorDirty)
		bdb->priorDirty->nextDirty = bdb->nextDirty;

	if (bdb->nextDirty)
		bdb->nextDirty->priorDirty = bdb->priorDirty;

	if (bdb == firstDirty)
		firstDirty = bdb->nextDirty;

	bdb->nextDirty = NULL;
	bdb->priorDirty = NULL;
}

void Cache::writePage(Bdb *bdb, int type)
{
	Sync writer(&bdb->syncWrite, "Cache::writePage(1)");
	writer.lock(Exclusive);

	if (!bdb->isDirty)
		{
		//Log::debug("Cache::writePage: page %d not dirty\n", bdb->pageNumber);
		markClean (bdb);

		return;
		}

	//ASSERT(!(bdb->flags & BDB_write_pending));
	Dbb *dbb = bdb->dbb;
	ASSERT(database);
	markClean (bdb);
	// time_t start = database->timestamp;
	Priority priority(database->ioScheduler);
	priority.schedule(PRIORITY_MEDIUM);

	try
		{
		INTERLOCKED_INCREMENT(dbb->dbbWrites);
		INTERLOCKED_INCREMENT(dbb->dbbPageWrites);
		dbb->writePage(bdb, type);
		}
	catch (SQLException& exception)
		{
		priority.finished();

		if (exception.getSqlcode() != DEVICE_FULL)
			throw;

		database->setIOError(&exception);
		Thread *thread = Thread::getThread("Cache::writePage");

		for (bool error = true; error;)
			{
			if (thread->shutdownInProgress)
				return;

			thread->sleep(1000);

			try
				{
				priority.schedule(PRIORITY_MEDIUM);
				INTERLOCKED_INCREMENT(dbb->dbbWrites);
				INTERLOCKED_INCREMENT(dbb->dbbPageWrites);
				dbb->writePage(bdb, type);
				error = false;
				database->clearIOError();
				}
			catch (SQLException& exception2)
				{
				priority.finished();

				if (exception2.getSqlcode() != DEVICE_FULL)
					throw;
				}
			}
		}


	priority.finished();

	/***
	time_t delta = database->timestamp - start;

	if (delta > 1)
		Log::debug("Page %d took %d seconds to write\n", bdb->pageNumber, delta);
	***/

#ifdef STOP_PAGE
	if (bdb->pageNumber == STOP_PAGE)
		Log::debug("writing page %d/%d\n", bdb->pageNumber, dbb->tableSpaceId);
#endif

	bdb->isDirty = false;

	if (pageWriter && bdb->isRegistered)
		{
		bdb->isRegistered = false;
		pageWriter->pageWritten(bdb->dbb, bdb->pageNumber);
		}

	if (dbb->shadows)
		{
		Sync cloneLock (&dbb->syncClone, "Cache::writePage(2)");
		cloneLock.lock (Shared);

		for (DatabaseCopy *shadow = dbb->shadows; shadow; shadow = shadow->next)
			shadow->rewritePage(bdb);
		}
}

void Cache::analyze(Stream *stream)
{
	Sync dirtyLock (&syncDirty, "Cache::analyze");
	int inUse = 0;
	int dirty = 0;
	int dirtyList = 0;
	int total = 0;
	Bdb *bdb;

	// non-protected access to bdbs,curBdbs is DANGEROUS...
	for (int n = 0; n < curBdbs; n++)
		{
		bdb = &(bdbs[n]);
		++total;

		if (bdb->isDirty)
			++dirty;

		if (bdb->useCount)
			++inUse;
		}

	dirtyLock.lock (Shared);
	for (bdb = firstDirty; bdb; bdb = bdb->nextDirty)
		++dirtyList;

	dirtyLock.unlock();

	stream->format ("Cache: %d pages, %d in use, %d dirty, %d in dirty chain\n",
					total, inUse, dirty, dirtyList);
}

void Cache::validateUnique(Bdb *target)
{
	int	slot = PAGENUM_2_SLOT(target->pageNumber);

	// WARNING: unlocked walk of hash table.... DANGEROUS
	for (Bdb *bdb = hashTable [slot]; bdb; bdb = bdb->hash)
		ASSERT (bdb == target || !(bdb->pageNumber == target->pageNumber && bdb->dbb == target->dbb));
}

void Cache::freePage(Dbb *dbb, int32 pageNumber)
{
	int slot = PAGENUM_2_SLOT(pageNumber);
	Sync lockHash (&syncHashTable[PAGENUM_2_LOCK_INDEX(pageNumber, slot)], "Cache::freePage");
	Bdb *bdb;

	lockHash.lock(Exclusive);
	bdb = findBdb(dbb, pageNumber, slot);
	if (bdb != NULL)
		{
		if (bdb->isDirty)
			markClean(bdb);
		bdb->isDirty = false;
		hashTableRemove(bdb, slot);
		bdb->setPageHeader(PAGE_any, -1);
		moveToTail(bdb);
		}
}

void Cache::flush(Dbb *dbb)
{
	//Sync sync (&syncDirty, "Cache::flush(1)");
	//sync.lock (Exclusive);
	Sync sync (&syncObject, "Cache::flush(3)");
	sync.lock (Shared);

	for (int n = 0; n < curBdbs; n++)
		{
		Bdb * bdb = &(bdbs[n]);
		if (bdb->dbb == dbb)
			{
			if (bdb->isDirty)
				writePage(bdb, WRITE_TYPE_FORCE);

			bdb->dbb = NULL;
			}
		}
}

bool Cache::hasDirtyPages(Dbb *dbb)
{
	Sync dirtyLock (&syncDirty, "Cache::hasDirtyPages");
	dirtyLock.lock (Shared);

	for (Bdb *bdb = firstDirty; bdb; bdb = bdb->nextDirty)
		if (bdb->dbb == dbb)
			{
			return true;
			}

	return false;
}


void Cache::setPageWriter(PageWriter *writer)
{
	pageWriter = writer;
}

void Cache::validateCache(void)
{
	//MemMgrValidate(bufferSpace);
}

Bdb* Cache::trialFetch(Dbb* dbb, int32 pageNumber, LockType lockType)
{
#ifdef PERFORMANCE_TREE_THREAD_IMPLEMENT_MARKING
	if (panicShutdown)
		{
		Thread *thread = Thread::getThread("Cache::trialFetch");

		if (thread->pageMarks == 0)
			throw SQLError(RUNTIME_ERROR, "Emergency shut is underway");
		}
#endif // PERFORMANCE_TREE_THREAD_IMPLEMENT_MARKING

	ASSERT (pageNumber >= 0);
	Bdb *bdb;

	/* If we already have a buffer for this, we're done */
	bdb = lockFindBdbIncrementUseCount(dbb, pageNumber);
	if (bdb)
		{
		bdb->addRef(lockType  COMMA_ADD_HISTORY);
		bdb->decrementUseCount(REL_HISTORY);
		moveToHead(bdb);
		}

	return bdb;
}

void Cache::syncFile(Dbb *dbb, const char *text)
{
	const char *fileName = dbb->fileName;
	int writes = dbb->dbbWritesSinceSync;
	time_t start = database->timestamp;
	dbb->sync();

	if (Log::isActive(LogInfo))
		{
		time_t delta = database->timestamp - start;

		if (delta > 1)
			Log::log(LogInfo, "%d: %s %s sync: %d pages in %d seconds\n",
					 database->deltaTime, fileName, text, writes, delta);
		}
}

bool Cache::continueWrite(Bdb* startingBdb)
{
	Dbb *dbb = startingBdb->dbb;
	int clean = 1;
	int dirty = 0;

	for (int32 pageNumber = startingBdb->pageNumber + 1, end = pageNumber + 8; pageNumber < end; ++pageNumber)
		{
		Bdb *bdb;

		bdb = lockFindBdbIncrementUseCount(dbb, pageNumber);
		if (!bdb)
			return dirty >= clean;

		if (bdb->isDirty)
			++dirty;
		else
			++clean;

		bdb->decrementUseCount(REL_HISTORY);
		if (dirty > clean)
			return true;

		}

	return dirty >= clean;
}

void Cache::ioThread(void* arg)
{
	((Cache*) arg)->ioThread();
}

void Cache::ioThread(void)
{
	Sync syncThread(&syncThreads, "Cache::ioThread");
	Sync flushLock(&syncFlush, "Cache::ioThread");
	Priority priority(database->ioScheduler);
	Thread *thread;
	unsigned char *rawBuffer, *startBuffer, *endBuffer;

	syncThread.lock(Shared);
	thread = Thread::getThread("Cache::ioThread");
#if PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1 && PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0
	thread->DisableTosser();
#endif // PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1 && PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0
	// get a buffer that we can align
	rawBuffer = new unsigned char[ASYNC_BUFFER_SIZE + DISK_BUFFER_ALIGNMENT];

	// begining of the buffer aligned for faster DMA
	startBuffer = (unsigned char *)((uint64)rawBuffer & (~(DISK_BUFFER_ALIGNMENT - 1)));
	if (startBuffer < rawBuffer)
		startBuffer += DISK_BUFFER_ALIGNMENT;

	// end of the buffer aligned to pageSize byte boundary so we can't overflow
	endBuffer = startBuffer + pageSize * ((ASYNC_BUFFER_SIZE) / pageSize);

	flushLock.lock(Exclusive);
	
	// Update that a new IO thread has started. Use flushLock to protect this.

	numberIoThreadsStarted++;

	// This is the main loop.  Write blocks until there's nothing to do, then sleep
	for (;;)
		{
		int32 pageNumber = flushBitmap->nextSet(0);
		int count;

		if (pageNumber >= 0)
			{
			Bdb *dirtyBDB;
			int	slot = PAGENUM_2_SLOT(pageNumber);

			flushBitmap->clear(pageNumber);
			// Look for the page to flush.
			// This page number may exist for multiple dbb(s)... thus while()
			while ((dirtyBDB = lockFindBdbForWriteIncrementUseCount(pageNumber, slot)) != NULL)
				{
				Bdb *bdbList;
				UCHAR *curBuf;
				Dbb *curDBD;

				bdbList = NULL;
				curBuf = startBuffer;
				count = 0;
				curDBD = dirtyBDB->dbb;

				// get linear adjecent neighbors
				while (curBuf < endBuffer)
					{
					dirtyBDB->addRef(Shared  COMMA_ADD_HISTORY);
					memcpy(curBuf, dirtyBDB->buffer, (size_t)pageSize);
					markClean(dirtyBDB);
					dirtyBDB->flushIt = false;
					dirtyBDB->isDirty = false;
					dirtyBDB->release(REL_HISTORY);
					++count;

					// TODO: fix syncWrite
					// syncWrite is held for a LONG time, and there
					// are MANY held!!
					dirtyBDB->syncWrite.lock(NULL, Exclusive);
					dirtyBDB->ioThreadNext = bdbList;
					bdbList = dirtyBDB;

					//ASSERT(!(dirtyBDB->flags & BDB_write_pending));
					//dirtyBDB->flags |= BDB_write_pending;
					//memcpy(curBuf, dirtyBDB->buffer, pageSize);
					curBuf += pageSize;

					dirtyBDB = lockFindBdbIncrementUseCount(curDBD, dirtyBDB->pageNumber + 1);
					if (dirtyBDB == NULL)
						break;

					if (!dirtyBDB->isDirty && !continueWrite(dirtyBDB))
						{
						dirtyBDB->decrementUseCount(REL_HISTORY);
						break;
						}

					} // while more buffer space available

				flushLock.unlock();
				//Log::debug(" %d Writing %s %d pages: %d - %d\n", thread->threadId, (const char*) curDBD->fileName, count, pageNumber, pageNumber + count - 1);
				int length = (int)(curBuf - startBuffer);
				priority.schedule(PRIORITY_LOW);

				try
					{
					INTERLOCKED_INCREMENT(curDBD->dbbWrites);
					INTERLOCKED_ADD(&(curDBD->dbbPageWrites), count);
					curDBD->writePages(pageNumber, length, startBuffer, WRITE_TYPE_FLUSH);
					priority.finished();
					}
				catch (SQLException& exception)
					{
					priority.finished();

					if (exception.getSqlcode() != DEVICE_FULL)
						throw;

					database->setIOError(&exception);

					for (bool error = true; error;)
						{
						if (thread->shutdownInProgress)
							{
							Bdb *next;

							for (Bdb *releaseBDB = bdbList; releaseBDB; releaseBDB = next)
								{
								//releaseBDB->flags &= ~BDB_write_pending;
								next = releaseBDB->ioThreadNext;
								releaseBDB->syncWrite.unlock(NULL, Exclusive);
								releaseBDB->decrementUseCount(REL_HISTORY);
								}

							return;
							}

						thread->sleep(1000);

						try
							{
							priority.schedule(PRIORITY_LOW);
							INTERLOCKED_INCREMENT(curDBD->dbbWrites);
							INTERLOCKED_ADD(&(curDBD->dbbPageWrites), count);
							curDBD->writePages(pageNumber, length, startBuffer, WRITE_TYPE_FLUSH);
							error = false;
							database->clearIOError();
							priority.finished();
							}
						catch (SQLException& exception2)
							{
							priority.finished();

							if (exception2.getSqlcode() != DEVICE_FULL)
								throw;
							}
						}
					}

				Bdb *next;

				for (Bdb *releaseBDB = bdbList; releaseBDB; releaseBDB = next)
					{
					//ASSERT(releaseBDB->flags & BDB_write_pending);
					//releaseBDB->flags &= ~BDB_write_pending;
					next = releaseBDB->ioThreadNext;
					releaseBDB->syncWrite.unlock(NULL, Exclusive);
					releaseBDB->decrementUseCount(REL_HISTORY);
					}

				flushLock.lock(Exclusive);
				++physicalWrites;

				} // while page number is dirty and in hash list
			}
		else
			{
			if (flushing)
				{
				int writes = physicalWrites;
				int pages = flushPages;
				int delta = (int) (database->timestamp - flushStart);
				int64 callbackArg = flushArg;
				flushing = false;
				flushArg = 0;
				flushLock.unlock();
				syncWait.unlock(NULL, Shared); // this lock is really an event notification

				if (writes > 0 && Log::isActive(LogInfo))
					Log::log(LogInfo, "%d: Cache flush: %d pages, %d writes in %d seconds (%d pps)\n",
							 database->deltaTime, pages, writes, delta, pages / MAX(delta, 1));

				if (callbackArg != 0)
					{
					try
						{
						database->pageCacheFlushed(callbackArg);
						}
						catch (...)
						{
							// Ignores any errors from writing the checkpoint
							// log record (ie. if we have issues with the serial log)
						}
					}
				}
			else
				flushLock.unlock();

			if (thread->shutdownInProgress)
				break;

#ifdef PERFORMANCE_TREE_PAGE_CACHE_KEEP_CLEAN
			thread->sleep(15000);
#else // PERFORMANCE_TREE_PAGE_CACHE_KEEP_CLEAN
			thread->sleep();
#endif // PERFORMANCE_TREE_PAGE_CACHE_KEEP_CLEAN

			flushLock.lock(Exclusive);
#ifdef PERFORMANCE_TREE_PAGE_CACHE_KEEP_CLEAN
			updateFlushBitmap();
#endif // PERFORMANCE_TREE_PAGE_CACHE_KEEP_CLEAN
			if (!flushing) 
				{
				// Check whether we have been requested to exit the IO thread.
				// Note that this is neccessary to hold the flush lock when
				// checking the shutdown status to avoid that a new 
				// flush request arriving just before the shutdown command is
				// overlooked.

				if (thread->shutdownInProgress)
					{
					flushLock.unlock();
					break;
					}
				flushLock.unlock();

				// No pending flush request so lets sleep

				thread->sleep();				

				flushLock.lock(Exclusive);
				}
			}
		} // for ever

	delete [] rawBuffer;
}

void Cache::shutdown(void)
{
	flush(QUAD_CONSTANT(0x1969196919691969));
	flushWait();
	// To avoid new flush requests we set status to shuttingDown

	Sync flushLock(&syncFlush, "Cache::shutdown(1)");
	flushLock.lock(Exclusive);
	shuttingDown = true;
	flushLock.unlock();

	shutdownThreads();
	Sync sync (&syncDirty, "Cache::shutdown(2)");
	sync.lock (Exclusive);

	for (Bdb *bdb = firstDirty; bdb; bdb = bdb->nextDirty)
		{
		INTERLOCKED_INCREMENT(bdb->dbb->dbbWrites);
		INTERLOCKED_INCREMENT(bdb->dbb->dbbPageWrites);
		bdb->dbb->writePage(bdb, WRITE_TYPE_SHUTDOWN);
		}
}

void Cache::shutdownNow(void)
{
	panicShutdown = true;
	shutdown();
}

void Cache::shutdownThreads(void)
{
	for (int n = 0; n < numberIoThreads; ++n)
		{
		database->threads->shutdown(ioThreads[n]);
		ioThreads[n] = 0;
		}

	Sync lockThreads(&syncThreads, "Cache::shutdownThreads");
	lockThreads.lock(Exclusive);
}

#ifdef CACHE_TRACE_FILE
void Cache::analyzeFlush(void)
{
	Dbb *dbb = NULL;
	Bdb *bdb;
	Sync dirtyLock (&syncDirty, "Cache::hasDirtyPages");

	dirtyLock.lock (Shared);
	for (bdb = firstDirty; bdb; bdb = bdb->nextDirty)
		if (bdb->dbb->tableSpaceId == 1)
			{
			dbb = bdb->dbb;

			break;
			}
	dirtyLock.unlock();

	if (!dbb)
		return;

	fprintf(traceFile, "-------- time %d -------\n", database->deltaTime);

	for (int pageNumber = 0; (pageNumber = flushBitmap->nextSet(pageNumber)) >= 0;)
		// non-protected access to hash table via findBdb()!
		if ( (bdb = findBdb(dbb, pageNumber)) )
			{
			int start = pageNumber;
			int type = bdb->buffer->pageType;

			// non-protected access to hash table via findBdb()!
			for (; (bdb = findBdb(dbb, ++pageNumber)) && bdb->flushIt;)
				;

			fprintf(traceFile, " %d flushed: %d to %d, first type %d\n", pageNumber - start, start, pageNumber - 1, type);

			// non-protected access to hash table via findBdb()!
			for (int max = pageNumber + 5; pageNumber < max && (bdb = findBdb(dbb, pageNumber)) && !bdb->flushIt; ++pageNumber)
				{
				if (bdb->isDirty)
					fprintf(traceFile, "     %d dirty not flushed, type %d \n", pageNumber, bdb->buffer->pageType);
				else
					fprintf(traceFile, "     %d not dirty, type %d\n", pageNumber, bdb->buffer->pageType);
				}
			}
		else
			++pageNumber;

	fflush(traceFile);
}

void Cache::openTraceFile(void)
{
	if (traceFile)
		closeTraceFile();

	traceFile = fopen(CACHE_TRACE_FILE, "a+");
	fprintf(traceFile, "Starting\n");
	setvbuf(traceFile, (char *) NULL, _IOLBF, 0);

}

void Cache::closeTraceFile(void)
{
	if (traceFile)
		{
		fclose(traceFile);
		traceFile = NULL;
		}
}
#else // CACHE_TRACE_FILE
void Cache::analyzeFlush(void)
{
}

void Cache::openTraceFile(void)
{
}

void Cache::closeTraceFile(void)
{
}
#endif // CACHE_TRACE_FILE

void Cache::startThreads()
{
	// Allocate memory for array with pointers to the IO threads

	ioThreads = new Thread*[numberIoThreads];
	memset(ioThreads, 0, numberIoThreads * sizeof(ioThreads[0]));
	numberIoThreadsStarted = 0;

	// Start the IO threads

	for (int n = 0; n < numberIoThreads; ++n)
		ioThreads[n] = database->threads->start("Cache::Cache", 
												&Cache::ioThread, this);

	// Wait for the IO threads to start

	while (true)
		{
		// numberIoThreadsStarted is protected by using syncFlush

		Sync sync(&syncFlush, "Cache::startThreads");
		sync.lock(Exclusive);

		if (numberIoThreadsStarted == numberIoThreads)
			break;

		sync.unlock();

		// Take a short sleep to avoid busy-waiting

		Thread::getThread("Cache::startThreads")->sleep(1);
		}
}

void Cache::flushWait(void)
{
	syncWait.lock(NULL, Exclusive); // this lock is really an event notification
	syncWait.unlock(NULL, Exclusive); // this lock is really an event notification
}

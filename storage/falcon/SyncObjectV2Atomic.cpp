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

#include "Engine.h"
#if PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1
// SyncObjectV2Atomic.cpp: implementation of the SyncObject class.
//
//////////////////////////////////////////////////////////////////////

/*********************************************************************/
/****************************** Includes *****************************/
/*********************************************************************/
#include <stdio.h>
#include <string.h>
#include <memory.h>
#include <stdarg.h>

#ifdef _WIN32
#  include <windows.h>
#endif

#include "SQLError.h"
#include "Thread.h"
#include "SyncObject.h"
#include "LinkedList.h"
#include "Log.h"

#include "Interlock.h"

#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
#  include "Sync.h"
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

namespace Nfs {

/*********************************************************************/
/****************************** Defines  *****************************/
/*********************************************************************/
#if PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0
#define SPIN_MASK 0x3F
#define SPIN_COUNT 8
#endif // PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0

#if PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1
#  define STATS_INC(_var_)	atomicfast_inc(&(_var_))
#  define STATS_DEC(_var_)	atomicfast_dec(&(_var_))
#  define STATS_READ(_var_)	atomicfast_read(&(_var_))
#  define STATS_ZERO(_var_)	atomicfast_set(&(_var_),0)
#else // PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1
#  define STATS_INC(_var_)	{}
#  define STATS_DEC(_var_)	{}
#  define STATS_READ(_var_)	(0)
#  define STATS_ZERO(_var_)	{}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1

// this one is separate from above as it is turned on via 2 #defines
#if PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1 || defined(TRACE_SYNC_OBJECTS)
#  define COLLISION_INC(_var_)	atomicfast_inc(&(_var_))
#  define COLLISION_DEC(_var_)	atomicfast_dec(&(_var_))
#  define COLLISION_READ(_var_)	atomicfast_read(&(_var_))
#  define COLLISION_ZERO(_var_)	atomicfast_set(&(_var_),0)
#else // PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1 || defined(TRACE_SYNC_OBJECTS)
#  define COLLISION_INC(_var_)	{}
#  define COLLISION_DEC(_var_)	{}
#  define COLLISION_READ(_var_)	(0)
#  define COLLISION_ZERO(_var_)	{}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1 || defined(TRACE_SYNC_OBJECTS)

/*********************************************************************/
/************************** Global Variables *************************/
/*********************************************************************/
#ifdef _DEBUG
#  undef THIS_FILE
static const char THIS_FILE[]=__FILE__;
#endif
const int64 DefaultTimeOutNano = 5ULL * 1000ULL * 1000ULL * 1000ULL;
const int64 MiliPerNano=1000ULL * 1000ULL;
const int64 SecsPerNano=1000ULL * 1000ULL * 1000ULL;
const long ExclusiveValue = -8192;

#if PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0
static inline void SpinStall(int Cycles)
{
	volatile int Counter = 0;
	for (int n = 0; n < Cycles; ++n)
		++Counter;
}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0

static inline void SET_EXCLUSIVE_THREAD(Thread **ExclusiveThread, Thread *curThread)
{
	//ASSERT(*ExclusiveThread == NULL);
	*ExclusiveThread = curThread;
}
static inline void CLEAR_EXCLUSIVE_THREAD(Thread **ExclusiveThread, Thread *curThread)
{
	//ASSERT(*ExclusiveThread == curThread);
	*ExclusiveThread = NULL;
}

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

/*********************************************************************/
SyncObject::SyncObject() : queueMutex("SyncObject::mutex")
{
	atomicfast_set(&(threadsSharing), 0);
	
	ExclusiveThread = NULL;
	ExclusiveRepeat = 0;
	waitingQueue = NULL;
#if PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0
	ThreadLockTracking = 1;
#endif // PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0

#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	givenName = NULL;
	atomicfast_set(&(curHistSlot),0);
	memset(HistoryArray,0x00, sizeof(HistoryArray));
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

	STATS_ZERO(sharedCallCount);
	STATS_ZERO(exclusiveCallCount);
	COLLISION_ZERO(collisionCallCount);
	STATS_ZERO(waitCallCount);
	STATS_ZERO(activeCount);
#if PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0 && PERFORMANCE_TREE_SYNC_OBJECT_TRACK_SPIN_EFFECTIVENESS == 1
	atomicfast_set(&(SpinSuccessShared),0);
	atomicfast_set(&(SpinLoopsShared),0);
	atomicfast_set(&(SpinSuccessExclusive),0);
	atomicfast_set(&(SpinLoopsExclusive),0);
#endif // PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0 && PERFORMANCE_TREE_SYNC_OBJECT_TRACK_SPIN_EFFECTIVENESS == 1
}

/*********************************************************************/
SyncObject::~SyncObject()
{
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	if (givenName != NULL) {
		free(givenName);
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	ASSERT(ExclusiveThread == NULL);
	ASSERT(ExclusiveRepeat == 0);
}

/*********************************************************************/
void SyncObject::lockMutex(void)
{
	queueMutex.lock();
}

/*********************************************************************/
void SyncObject::unlockMutex(void)
{
	queueMutex.unlock();
}

/*********************************************************************/
void Tosser(int timeout)
{
	throw SQLError(LOCK_TIMEOUT, "lock timed out after %d milliseconds\n", timeout);
}

/*********************************************************************/
void SyncObject::lock(Sync *curSync, LockType lType, int timeOutMiliSeconds)
{
	Thread *curThread;
	int RetVal;

	curThread = Thread::getThread("SyncObject::lock");

#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'L';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "lock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	// keep track of how many calls of each lType
	if (lType == Shared) {
		STATS_INC(sharedCallCount); // count types of different calls
	} else {
		STATS_INC(exclusiveCallCount); // count types of different calls
	}

	// if this thread has the exclusive lock already 
	//  then this is a repetitive lock so we count it and allow it
	if (ExclusiveThread == curThread) {
		// take a repetitive lock and return
		ExclusiveRepeat ++;
		STATS_INC(activeCount);
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'M';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "lock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
		return;
	}

#if PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0
	// Update the thread lock status for this lock
	if (ThreadLockTracking == 1) {
		curThread->TakeLock(this);
	}
#endif // PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0

	//////////////////////////////////////////////////////
	switch (lType) {
	case Shared:
		{
		RetVal = lockShared(curThread, curSync);
		if (RetVal == 0) {
			// we have a valid shared lock
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'S';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "lock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
			return;
		}

		// We have contention with another thread.
		// This is the difficult case
		// at this point we are already on the waiting queue

		// this will return on success or throw on error/timeout
		lockSharedContended(curThread, curSync, timeOutMiliSeconds);
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'T';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "lock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
		}
	break;
	case Exclusive:
		{
		RetVal = lockExclusive(curThread, curSync);
		if (RetVal == 0) {
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'E';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "lock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
			return;
		}

		// We have contention with another thread.
		// This is the difficult case
		// at this point we are on the waiting queue

		// this will return on success or throw on error/timeout
		lockExclusiveContended(curThread, curSync, timeOutMiliSeconds);
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'F';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "lock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
		}
	break;
	default:
		FATAL("unsupported lock lType %d in SyncObject.cpp",lType);
	break;
	} // switch(lType)
	//////////////////////////////////////////////////////
}

/*********************************************************************/
void SyncObject::unlock(Sync *curSync, LockType lType)
{
	Thread *curThread, *unlockThread;

	curThread = Thread::getThread("SyncObject::unlock");

#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'u';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "unlock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

	///////////////////////////
	// repetitive case
	// if this was a repetitive lock then decrement the counter and return
	if (ExclusiveThread == curThread) {
		if (ExclusiveRepeat > 0) {
			ExclusiveRepeat --;
			STATS_DEC(activeCount);
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'm';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "unlock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
			return;
		}
	}

#if PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0
	// Update the thread lock status for this lock
	if (ThreadLockTracking == 1) {
		curThread->ReleaseLock(this);
	}
#endif // PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0

	switch (lType) {
	case Shared:
		// Can't assert here in case we are in a race with an exclusive
		//ASSERT(atomicfast_read(&(threadsSharing)) > 0);
		if (atomicfast_dec_return(&(threadsSharing)) == 0) {
			grantNextLock(curThread, Exclusive);
		}
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 's';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "unlock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	break;
	case Exclusive:
#ifdef KELLY_ENSURE_UNLOCKER_WAS_LOCKER
		ASSERT(ExclusiveThread == curThread);
		unlockThread = curThread;
#else // KELLY_ENSURE_UNLOCKER_WAS_LOCKER
		unlockThread = ExclusiveThread;
#endif // KELLY_ENSURE_UNLOCKER_WAS_LOCKER
		// unlock exclusive
		CLEAR_EXCLUSIVE_THREAD(&ExclusiveThread, unlockThread);
		// unlock atomic
		if (atomicfast_sub_return(ExclusiveValue, &(threadsSharing)) == 0) {
			grantNextLock(curThread, Exclusive);
		}
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'e';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "unlock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	break;
	default:
		FATAL("unsupported lock lType %d in SyncObject.cpp",lType);
	break;
	} // switch(lType)

	STATS_DEC(activeCount);
	return;
}

/*********************************************************************/
void SyncObject::unlock(void)
{
	Thread *curThread;

	curThread = Thread::getThread("SyncObject::unlock()");

#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'v';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = "unlock";
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = None;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

	if (ExclusiveThread == NULL) {
		unlock(NULL, Shared);
	} else {
		if (ExclusiveThread == waitingQueue) {
			unlock(NULL, Shared);
		} else {
			unlock(NULL, Exclusive);
		}
	}
}

/*********************************************************************/
void SyncObject::downGrade(LockType lType)
{
	Thread *curThread;

	curThread = Thread::getThread("SyncObject::downGrade");

#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'D';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = "downGrade";
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

	ASSERT(ExclusiveThread == curThread);
	ASSERT(ExclusiveRepeat == 0);
	ASSERT(lType == Shared);

	// convert the exclusive lock into a shared lock
	atomicfast_inc(&(threadsSharing));

	// unlock exclusive
	CLEAR_EXCLUSIVE_THREAD(&ExclusiveThread, curThread);
	// unlock atomic
	if (atomicfast_sub_return(ExclusiveValue, &(threadsSharing)) == 0) {
		FATAL("How did we get ZERO on a downgrade");
	}
	grantNextLock(curThread, Shared);
}

/*********************************************************************/
int SyncObject::lockShared(Thread *curThread, Sync *curSync)
{
#if PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0
	int SpinLoop=0;

	for (SpinLoop = 0 ; SpinLoop < SPIN_COUNT; SpinLoop ++) {
#endif // PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0
		// FAST PATH... assume no contention

		// attempt a shared lock (presume success)
		// double check the "successful lock" criteria
		if (atomicfast_inc_return(&(threadsSharing)) > 0) {
			// vaild shared lock via FAST path
			STATS_INC(activeCount);
#if PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0 && PERFORMANCE_TREE_SYNC_OBJECT_TRACK_SPIN_EFFECTIVENESS == 1
			if (SpinLoop != 0) {
				atomicfast_inc(&(SpinSuccessShared));
				atomicfast_add(SpinLoop, &(SpinLoopsShared));
			}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0 && PERFORMANCE_TREE_SYNC_OBJECT_TRACK_SPIN_EFFECTIVENESS == 1
			return(0);  // zero... success
		} else {
			// lost race to an exclusive thread, back out the lock
			if (atomicfast_dec_return(&(threadsSharing)) == 0) {
				grantNextLock(curThread, Exclusive);
			}
#if PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0
			if (SpinLoop == 0) {
				curThread->backoff = curThread->random & SPIN_MASK;
			} else {
				curThread->backoff += curThread->random & SPIN_MASK;
			}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0
		}
#if PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0
		SpinStall(curThread->backoff);
	} // for 100 attempts
#endif // PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0

	return(-1);
}

/*********************************************************************/
int SyncObject::lockExclusive(Thread *curThread, Sync *curSync)
{
#if PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0
	int SpinLoop=0;

	for (SpinLoop = 0 ; SpinLoop < SPIN_COUNT; SpinLoop ++) {
#endif // PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0
		// FAST PATH... assume no contention

		// attempt a exclusive lock (presume success)
		// double check the "successful lock" criteria
		// NOTE:  we are ADDING a NEGATIVE value
		if (atomicfast_add_return(ExclusiveValue, &(threadsSharing)) == ExclusiveValue) {
			// vaild exclusive lock
			SET_EXCLUSIVE_THREAD(&ExclusiveThread, curThread);
			STATS_INC(activeCount);
#if PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0 && PERFORMANCE_TREE_SYNC_OBJECT_TRACK_SPIN_EFFECTIVENESS == 1
			if (SpinLoop != 0) {
				atomicfast_inc(&(SpinSuccessExclusive));
				atomicfast_add(SpinLoop, &(SpinLoopsExclusive));
			}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0 && PERFORMANCE_TREE_SYNC_OBJECT_TRACK_SPIN_EFFECTIVENESS == 1
			return(0);  // zero... success
		} else {
			// lost race to an exclusive thread, back out the lock
			if (atomicfast_sub_return(ExclusiveValue, &(threadsSharing)) == 0) {
				grantNextLock(curThread, Exclusive);
			}
#if PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0
			if (SpinLoop == 0) {
				curThread->backoff = curThread->random & SPIN_MASK;
			} else {
				curThread->backoff += curThread->random & SPIN_MASK;
			}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0
		}
#if PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0
		SpinStall(curThread->backoff);
	} // for 100 attempts
#endif // PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0

	return(-1);
}

/*********************************************************************/
int SyncObject::lockSharedContended(Thread *curThread, Sync *curSync, int timeOutMiliSeconds)
{
	int64 timeOutNanoSeconds;

	// We have contention with another thread.
	// This is the difficult case

	// fast path failed, get on queue for notification
	appendToQueue(curSync, Shared, curThread);

	// if we were given a timeout, use the timeout
	if (timeOutMiliSeconds > 0) {
		timeOutNanoSeconds = (int64)timeOutMiliSeconds * MiliPerNano;
	}  else {
		// use a default timeout
		// we'll loop forever waking once in a while (5 seconds)
		timeOutNanoSeconds = DefaultTimeOutNano;
	}

	// contendend shared lock
	do {
		// attempt a shared lock (presume success)
		// double check the "successful lock" criteria
		if (atomicfast_inc_return(&(threadsSharing)) > 0) {
			// vaild shared lock

			// get out of the queue
			removeFromQueue(curThread);

			// try to wake the next one in line
			grantNextLock(curThread, Shared);

			// Count this one
			STATS_INC(activeCount);
			return(0);  // zero... success
		} else {
			// lost race to an exclusive thread, back out the lock
			if (atomicfast_dec_return(&(threadsSharing)) == 0) {
				grantNextLock(curThread, Exclusive);
			}
		}

		// we must wait our turn
		STATS_ZERO(waitCallCount);
		timeOutNanoSeconds = curThread->sleepNano(timeOutNanoSeconds);

		// timeout of 0 means forever
		if (timeOutMiliSeconds == 0) {
			timeOutNanoSeconds = DefaultTimeOutNano;
		}

		// set thread variables so we do sleep on next call instead of spinning
		if (timeOutNanoSeconds > 0) {
			curThread->prepareWaitForLock(Shared);
		}
	} while (timeOutNanoSeconds > 0);

	// we've timed out

	// get out of the queue
	removeFromQueue(curThread);

	// try to wake the next one in line, this may be spurious so all
	// threads need to check their criteria after being woke up
	// TODO: what lType of lock should be allowed Next?
	grantNextLock(curThread, Shared);

	// we've timed out but this was expected
	if (timeOutMiliSeconds > 0) {
		Tosser(timeOutMiliSeconds);
		//throw SQLError(LOCK_TIMEOUT, "shared lock timed out after %d milliseconds\n", timeOutMiliSeconds);
	} else {
		FATAL("Timed out but we were given a 'forever' value");
	}
	return(-1); // we never reach this
}

/*********************************************************************/
int SyncObject::lockExclusiveContended(Thread *curThread, Sync *curSync, int timeOutMiliSeconds)
{
	int64 timeOutNanoSeconds;

	// We have contention with another thread.
	// This is the difficult case

	// fast path failed, get on queue for notification
	appendToQueue(curSync, Shared, curThread);

	// if we were given a timeout, use the timeout
	if (timeOutMiliSeconds > 0) {
		timeOutNanoSeconds = (int64)timeOutMiliSeconds * MiliPerNano;
	}  else {
		timeOutNanoSeconds = DefaultTimeOutNano;
	}

	do {
		// attempt a exclusive lock (presume success)
		// double check the "successful lock" criteria
		// NOTE:  we are ADDING a NEGATIVE value
		if (atomicfast_add_return(ExclusiveValue, &(threadsSharing)) == ExclusiveValue) {
			// vaild exclusive lock
			SET_EXCLUSIVE_THREAD(&ExclusiveThread, curThread);
			// get out of the queue
			removeFromQueue(curThread);
			STATS_INC(activeCount);
			return(0);  // zero... success
		} else {
			// lost race to an exclusive thread, back out the lock
			if (atomicfast_sub_return(ExclusiveValue, &(threadsSharing)) == 0) {
				grantNextLock(curThread, Exclusive);
			}
		}

		// we must wait our turn
		STATS_ZERO(waitCallCount);
		timeOutNanoSeconds = curThread->sleepNano(timeOutNanoSeconds);

		// timeout of 0 means forever
		if (timeOutMiliSeconds == 0) {
			timeOutNanoSeconds = DefaultTimeOutNano;
		}

		// set thread variables so we do sleep on next call instead of spinning
		if (timeOutNanoSeconds > 0) {
			curThread->prepareWaitForLock(Shared);
		}
	} while (timeOutNanoSeconds > 0);

	// we've timed out

	// get out of the queue
	removeFromQueue(curThread);

	// try to wake the next one in line, this may be spurious so all
	// threads need to check their criteria after being woke up
	// TODO: what type of lock should be allowed Next?
	grantNextLock(curThread, Shared);

	// we've timed out but this was expected
	if (timeOutMiliSeconds > 0) {
		Tosser(timeOutMiliSeconds);
		throw SQLError(LOCK_TIMEOUT, "exclusive lock timed out after %d milliseconds\n", timeOutMiliSeconds);
	} else {
		FATAL("Timed out but we were given a 'forever' value");
	}
	return(-1); // we never reach this
}

/*********************************************************************/
void SyncObject::grantNextLock(Thread *curThread, LockType lAllowed)
{

#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'G';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = "grantNextLock";
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = None;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

	// Get the mutex to avoid any race conditions
	queueMutex.lock();

	if (waitingQueue != NULL) {
		Thread *waiter;

		waiter = waitingQueue;
		switch (lAllowed) {
		case Shared:
			// allow shared threads access anytime there is NOT an exclusive lock
			for (waiter = waitingQueue; waiter; waiter = waiter->queue) {
				if (waiter->getLockType() == Shared) {
					waiter->wake();
				}
			} // for all of queue
		break;
		case Exclusive:
				waiter->wake();
		break;
		default:
			FATAL("unsupported lock lType %d in SyncObject.cpp",lAllowed);
		break;
		} // switch(lAllowed)
	}
	queueMutex.unlock();
	return;
}

/*********************************************************************/
bool SyncObject::ourExclusiveLock(void)
{
	if (ExclusiveThread == NULL) {
		return false;
	}

	return ExclusiveThread == Thread::getThread("SyncObject::ourExclusiveLock");
}

/*********************************************************************/
/*********************************************************************/
/*********************************************************************/
void SyncObject::appendToQueue(Sync *curSync, LockType lType, Thread *curThread)
{
	Thread * *queue_end;

#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'A';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "appendToQueue");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

	curThread->queue = NULL;
	curThread->prepareWaitForLock(lType);
	//thread->lockType = lType;

	COLLISION_INC(collisionCallCount); // count types of different calls

	// Get the mutex to avoid any race conditions
	queueMutex.lock();

	// find end of list.  makeing sure I'm not already on the list
	for (queue_end = &waitingQueue; *queue_end; queue_end = &(*queue_end)->queue) {
#ifdef KELLY_CHECK_FOR_SAME_THREAD_DEADLOCK
		if (*queue_end == curThread) {
			LOG_DEBUG ("Apparent single thread deadlock for thread %d (%x)\n", curThread->threadId, curThread);

			for (Thread *err_thread = waitingQueue; err_thread; err_thread = err_thread->queue) {
				err_thread->print();
			}
			queueMutex.unlock();
			throw SQLEXCEPTION (BUG_CHECK, "Single thread deadlock");
		}
#endif // KELLY_CHECK_FOR_SAME_THREAD_DEADLOCK
	} // for all of queue

	// put me on the END of the list
	*queue_end = curThread;

	queueMutex.unlock();
}

/*********************************************************************/
void SyncObject::prefixToQueue(Sync *curSync, LockType lType, Thread *curThread)
{
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'P';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "prefixToQueue");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	curThread->queue = NULL;
	curThread->prepareWaitForLock(lType);
	//thread->lockType = lType;

	COLLISION_INC(collisionCallCount); // count types of different calls

	// Get the mutex to avoid any race conditions
	queueMutex.lock();

#ifdef KELLY_CHECK_FOR_SAME_THREAD_DEADLOCK
	Thread *queue_walker;

	// make sure I'm not already on the list
	for (queue_walker = waitingQueue; queue_walker; queue_walker = queue_walker->queue) {
		if (queue_walker == curThread) {
			LOG_DEBUG ("Apparent single thread deadlock for thread %d (%x)\n", curThread->threadId, curThread);

			for (Thread *err_thread = waitingQueue; err_thread; err_thread = err_thread->queue) {
				err_thread->print();
			}
			queueMutex.unlock();
			throw SQLEXCEPTION (BUG_CHECK, "Single thread deadlock");
		}
	} // for all of queue
#endif // KELLY_CHECK_FOR_SAME_THREAD_DEADLOCK

	// put me on the FRONT of the list
	curThread->queue = waitingQueue;
	waitingQueue = curThread;

	queueMutex.unlock();
}

/*********************************************************************/
void SyncObject::removeFromQueue(Thread *curThread)
{
	Thread* *queue_walker;
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'R';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = "removeFromQueue";
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = ExclusiveThread;
	HistoryArray[useHistoryIdx].waitingThread = waitingQueue;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = None;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

	// Get the mutex to avoid any race conditions
	queueMutex.lock();

	// remove me from the list
	for (queue_walker = &waitingQueue; *queue_walker; queue_walker = &(*queue_walker)->queue) {
		if (*queue_walker == curThread) {
			*queue_walker = curThread->queue;
			break;
		}
	} // for all of queue

	queueMutex.unlock();
	curThread->prepareWaitForLock(None);
}

/*********************************************************************/
/*********************************************************************/
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
/*********************************************************************/
void SyncObject::setName(const char* string)
{
	givenName = strdup(string);
}

/*********************************************************************/
const char*	SyncObject::getName(void)
{
	return givenName;
}

/*********************************************************************/
const char*	SyncObject::getLocation(void)
{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_read(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	return(HistoryArray[useHistoryIdx].callerLocation);
}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

/*********************************************************************/
void SyncObject::findLocks (LinkedList &threads, LinkedList &syncObjects)
{
}

#ifdef TRACE_SYNC_OBJECTS
/*********************************************************************/
int SyncObject::getCollisionCount(void)
{
	return(COLLISION_READ(collisionCallCount)); // count types of different calls
}
#endif // TRACE_SYNC_OBJECTS

#if PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0
/*********************************************************************/
void SyncObject::ignoreThreadTracking(void)
{
	ThreadLockTracking = 0;
}
#endif // PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0

} // namespace Nfs

#endif // PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1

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
// SyncObjectTracked.cpp: implementation of the SyncObjectTracked class.
//
//////////////////////////////////////////////////////////////////////

/*********************************************************************/
/****************************** Includes *****************************/
/*********************************************************************/
#include <stdio.h>
#include <string.h>
#include <memory.h>
#include <stdarg.h>
#include <stdint.h>
#include <inttypes.h>
#include <pthread.h>

#ifdef _WIN32
#  include <windows.h>
#  undef ERROR
#  undef ASSERT
#  undef TRACE
#endif

#include "SQLError.h"
#include "Thread.h"
#include "SyncObject.h"
#include "SyncObjectTracked.h"
#include "LinkedList.h"
#include "Log.h"
#include "Sync.h"

#include "Interlock.h"

/*********************************************************************/
/****************************** Defines  *****************************/
/*********************************************************************/
#if PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1
#  define STATS_INC(_var_)  atomicfast_inc(&(_var_))
#  define STATS_DEC(_var_)  atomicfast_dec(&(_var_))
#  define STATS_READ(_var_) atomicfast_read(&(_var_))
#  define STATS_ZERO(_var_) atomicfast_set(&(_var_),0)
#else // PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1
#  define STATS_INC(_var_)  {}
#  define STATS_DEC(_var_)  {}
#  define STATS_READ(_var_) (0)
#  define STATS_ZERO(_var_) {}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1

/*********************************************************************/
/************************** Global Variables *************************/
/*********************************************************************/
#ifdef _DEBUG
#  undef THIS_FILE
static const char THIS_FILE[]=__FILE__;
#endif
const int64_t DefaultTimeOutNano = 5ULL * 1000ULL * 1000ULL * 1000ULL;
const int64_t MiliPerNano=1000ULL * 1000ULL;
const int64_t SecsPerNano=1000ULL * 1000ULL * 1000ULL;

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

/*********************************************************************/
SyncObjectTracked::SyncObjectTracked()
{
	for (int Loop = 0; Loop < SYNCOBJECT_TRACKED_MAX_TRACKED ; Loop ++) {
		TrackedThd[Loop] = NULL;
		TrackedThreadRptCount[Loop] = 0;
	} // for all tracked threads
}

/*********************************************************************/
SyncObjectTracked::~SyncObjectTracked()
{
	for (int Loop = 0; Loop < SYNCOBJECT_TRACKED_MAX_TRACKED ; Loop ++) {
		ASSERT(TrackedThd[Loop] == NULL);
		ASSERT(TrackedThreadRptCount[Loop] == 0);
	} // for all tracked threads
}

/*********************************************************************/
void SyncObjectTracked::lock(Sync *curSync, LockType lType, int timeOutMiliSeconds)
{
	Thread *curThread;
	int64_t timeOutNanoSeconds=1000ULL * 1000ULL; // 1 milisecond

	curThread = Thread::getThread("SyncObjectTracked::lock");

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
	HistoryArray[useHistoryIdx].exclusiveThread = TrackedThd[0];
	HistoryArray[useHistoryIdx].waitingThread = NULL;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

	// if this thread has the exclusive lock already 
	//  then this is a repetitive lock so we count it and allow it
	if (TrackedThd[0] == curThread) {
		// take a repetitive lock and return
		TrackedThreadRptCount[0] ++;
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
	HistoryArray[useHistoryIdx].exclusiveThread = TrackedThd[0];
	HistoryArray[useHistoryIdx].waitingThread = NULL;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
		return;
	} else {
		// if this thread is a tracked thread
		//  then this is a repetitive lock and we count it and allow it
		for (int Loop = 1; Loop < SYNCOBJECT_TRACKED_MAX_TRACKED ; Loop ++) {
			if (TrackedThd[Loop] == curThread) {
				ASSERT(lType == Shared);
				// take a repetitive lock and return
				TrackedThreadRptCount[Loop] ++;
				STATS_INC(activeCount);
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 'N';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "lock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = TrackedThd[0];
	HistoryArray[useHistoryIdx].waitingThread = NULL;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
				return;
			}
		} // for all tracked threads
	}

	SyncObject::lock(curSync, lType, timeOutMiliSeconds);

	//////////////////////////////////////////////////////
	switch (lType) {
	case Exclusive:
			if (COMPARE_EXCHANGE_POINTER(&TrackedThd[0], NULL, curThread)) {
				// success with Tracked lock.
				return;
			}
	break;
	case Shared:
		do {
			for (int Loop = 1; Loop < SYNCOBJECT_TRACKED_MAX_TRACKED ; Loop ++) {
				if (COMPARE_EXCHANGE_POINTER(&TrackedThd[Loop], NULL, curThread)) {
					// success with Tracked lock.
					return;
				}
			} // for all tracked threads

			// There are NOT enough tracked slots so
			// we must wait our turn
			curThread->prepareWaitForLock(None);
			timeOutNanoSeconds = curThread->sleepNano(timeOutNanoSeconds);
			// timeout of 0 means forever
			if (timeOutMiliSeconds == 0) {
				timeOutNanoSeconds = 1000 * 1000; // 1 mili second
			} else {
				timeOutMiliSeconds --;
			}
		} while ( timeOutMiliSeconds >= 0);
	break;
	default:
		FATAL("unsupported lock lType %d in SyncObject.cpp",lType);
	break;
	} // switch(lType)
	//////////////////////////////////////////////////////

	// failed adding myself to the tracking list, so release the lock
	SyncObject::unlock(curSync, lType);

	throw SQLError(LOCK_TIMEOUT, "tracked lock timed out after %d milliseconds\n", timeOutMiliSeconds);

	return; // we never reach this
}

/*********************************************************************/
void SyncObjectTracked::unlock(Sync *curSync, LockType lType)
{
	Thread *curThread;
	int Loop;

	curThread = Thread::getThread("SyncObjectTracked::unlock2");

#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = 't';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "unlock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = TrackedThd[0];
	HistoryArray[useHistoryIdx].waitingThread = NULL;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

	///////////////////////////
	// repetitive case
	// if this was a repetitive lock then decrement the counter and return
	for (Loop = 0; Loop < SYNCOBJECT_TRACKED_MAX_TRACKED ; Loop ++) {
		if (TrackedThd[Loop] == curThread) {
			if (TrackedThreadRptCount[Loop] > 0) {
				TrackedThreadRptCount[Loop]--;
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	{
	int useHistoryIdx;
	useHistoryIdx = atomicfast_inc_return(&(curHistSlot));
	useHistoryIdx &= HISTORY_MASK;
	HistoryArray[(useHistoryIdx + 1) & HISTORY_MASK].whatFunction = 'H';
	HistoryArray[useHistoryIdx].whatFunction = (Loop == 0) ? 'm':'n';
	HistoryArray[useHistoryIdx].callerThread = curThread;
	HistoryArray[useHistoryIdx].callerLocation = (curSync ? curSync->location : "unlock");
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	HistoryArray[useHistoryIdx].exclusiveThread = TrackedThd[0];
	HistoryArray[useHistoryIdx].waitingThread = NULL;
	HistoryArray[useHistoryIdx].shareCount = atomicfast_read(&(threadsSharing));
	HistoryArray[useHistoryIdx].activeCount = STATS_READ(activeCount);
	HistoryArray[useHistoryIdx].lType = lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
				return;
			} else {
				if (COMPARE_EXCHANGE_POINTER(&TrackedThd[Loop], curThread, NULL)) {
					// success with Tracked release
					break;
				} else {
					throw SQLEXCEPTION (BUG_CHECK, "Failed to release a tracking slot that was mine!!!");
				}
			}
		}
	} // for all tracked threads

	if (Loop == SYNCOBJECT_TRACKED_MAX_TRACKED) {
		throw SQLEXCEPTION (BUG_CHECK, "Unable to find thread in tracking array");

	}
	SyncObject::unlock(curSync, lType);
}

/*********************************************************************/
void SyncObjectTracked::unlock(void)
{
	Thread *curThread;
	int Loop;

	curThread = Thread::getThread("SyncObjectTracked::unlock");

	///////////////////////////
	// repetitive case
	// if this was a repetitive lock then decrement the counter and return
	for (Loop = 0; Loop < SYNCOBJECT_TRACKED_MAX_TRACKED ; Loop ++) {
		if (TrackedThd[Loop] == curThread) {
			if (TrackedThreadRptCount[Loop] > 0) {
				TrackedThreadRptCount[Loop]--;
				return;
			} else {
				if (COMPARE_EXCHANGE_POINTER(&TrackedThd[Loop], curThread, NULL)) {
					// success with Tracked release
					break;
				} else {
					throw SQLEXCEPTION (BUG_CHECK, "Failed to release a tracking slot that was mine!!!");
				}
			}
		}
	} // for all tracked threads

	if (Loop == SYNCOBJECT_TRACKED_MAX_TRACKED) {
		throw SQLEXCEPTION (BUG_CHECK, "Unable to find thread in tracking array");

	}
	SyncObject::unlock();
}
#endif // PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1

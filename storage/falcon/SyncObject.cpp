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

// SyncObject.cpp: implementation of the SyncObject class.
//
//////////////////////////////////////////////////////////////////////

/*
	SyncObject is a shared / exclusive lock. All of its state is protected by a
	pthread mutex, and threads which have to wait do so on a condition variable.

	pthread_rwlock_t is not enough, because Falcon relies on all of these:

	- The exclusive owner can lock again, either shared or exclusive.
	- A thread can take a shared lock which it already holds, so a waiting
	  writer must not hold up new readers.
	- An exclusive lock can be downgraded to shared.
	- A lock can be released by a different thread from the one which took it.
*/

#include "Engine.h"
#if PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 0

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <sys/time.h>

#include "SyncObject.h"
#include "Thread.h"
#include "Sync.h"
#include "SyncHandler.h"
#include "Interlock.h"
#include "Log.h"
#include "SQLError.h"
#include "Stream.h"
#include "InfoTable.h"

namespace Nfs {

#ifdef TRACE_SYNC_OBJECTS

#define BUMP(counter)			++counter

static const int				MAX_SYNC_OBJECTS = 300000;
static volatile INTERLOCK_TYPE	nextSyncObjectId;
static SyncObject				*syncObjects[MAX_SYNC_OBJECTS];

#else
#define BUMP(counter)
#endif

#ifdef _DEBUG
#undef THIS_FILE
static const char THIS_FILE[]=__FILE__;
#endif

static inline void check(int ret, const char *what)
{
	if (ret)
		Error::error("SyncObject: %s failed, errno %d", what, ret);
}

SyncObject::SyncObject()
{
	check(pthread_mutex_init(&mutex, NULL), "pthread_mutex_init");
	check(pthread_cond_init(&sharedCondition, NULL), "pthread_cond_init");
	check(pthread_cond_init(&exclusiveCondition, NULL), "pthread_cond_init");
	lockState = 0;
	monitorCount = 0;
	sharedWaiters = 0;
	exclusiveWaiters = 0;
	exclusiveThread = NULL;

#ifdef TRACE_SYNC_OBJECTS
	sharedCount = 0;
	collisionCount = 0;
	exclusiveCount = 0;
	waitCount = 0;
	queueLength = 0;
	location = NULL;
	name = NULL;
	objectId = INTERLOCKED_INCREMENT(nextSyncObjectId);

	if (objectId < MAX_SYNC_OBJECTS)
		syncObjects[objectId] = this;
#endif
}

SyncObject::~SyncObject()
{
	ASSERT(lockState == 0);

#ifdef TRACE_SYNC_OBJECTS
	if (objectId < MAX_SYNC_OBJECTS)
		syncObjects[objectId] = NULL;
#endif

	pthread_cond_destroy(&exclusiveCondition);
	pthread_cond_destroy(&sharedCondition);
	pthread_mutex_destroy(&mutex);
}

void SyncObject::lock(Sync *sync, LockType type, int timeout)
{
#ifdef TRACE_SYNC_OBJECTS
	location = (sync ? sync->location : NULL);

#ifdef USE_FALCON_SYNC_HANDLER
	SyncHandler *syncHandler = getFalconSyncHandler();
	if (sync && syncHandler)
		syncHandler->addLock(this, location, type);
#endif
#endif

	ASSERT(type == Shared || type == Exclusive);

	// Finding our thread can take other locks, so do it before we hold the mutex.
	// A shared lock only needs to know if somebody has the lock exclusively.

	Thread *thread = NULL;

	if (type == Exclusive || lockState < 0)
		thread = Thread::getThread("SyncObject::lock");

	check(pthread_mutex_lock(&mutex), "pthread_mutex_lock");

	if (lockState < 0 && !thread)
		{
		check(pthread_mutex_unlock(&mutex), "pthread_mutex_unlock");
		thread = Thread::getThread("SyncObject::lock");
		check(pthread_mutex_lock(&mutex), "pthread_mutex_lock");
		}

	if (type == Shared)
		BUMP(sharedCount);
	else
		BUMP(exclusiveCount);

	if (lockState < 0 && exclusiveThread == thread)
		++monitorCount;
	else
		{
		if (!available(type) && !wait(type, thread, timeout))
			{
			check(pthread_mutex_unlock(&mutex), "pthread_mutex_unlock");
			timedout(timeout);
			}

		if (type == Shared)
			++lockState;
		else
			{
			lockState = -1;
			exclusiveThread = thread;
			}
		}

	check(pthread_mutex_unlock(&mutex), "pthread_mutex_unlock");
	DEBUG_FREEZE;
}

// Wait until the lock is available. The mutex is held on entry and on return.
// Return false if it is still not available after the timeout.

bool SyncObject::wait(LockType type, Thread *thread, int timeout)
{
	pthread_cond_t *condition = (type == Shared) ? &sharedCondition : &exclusiveCondition;
	int &waiters = (type == Shared) ? sharedWaiters : exclusiveWaiters;
	struct timespec limit;
	int ret = 0;

	if (timeout)
		{
		struct timeval now;
		gettimeofday(&now, NULL);
		int64 micros = (int64) now.tv_usec + (int64) timeout * 1000;
		limit.tv_sec = now.tv_sec + micros / 1000000;
		limit.tv_nsec = (micros % 1000000) * 1000;
		}

	BUMP(waitCount);
	BUMP(collisionCount);
	++waiters;

#ifdef TRACE_SYNC_OBJECTS
	queueLength += sharedWaiters + exclusiveWaiters;
#endif

	while (!available(type) && ret != ETIMEDOUT)
		{
		ret = (timeout) ? pthread_cond_timedwait(condition, &mutex, &limit)
						: pthread_cond_wait(condition, &mutex);

		if (ret != ETIMEDOUT)
			check(ret, "pthread_cond_wait");
		}

	--waiters;

	return available(type);
}

// Tell waiting threads that the lock may be available. This must be called with
// the mutex held: once we let go of it, somebody may delete this object.

void SyncObject::wakeWaiters(void)
{
	if (sharedWaiters)
		check(pthread_cond_broadcast(&sharedCondition), "pthread_cond_broadcast");

	if (exclusiveWaiters && lockState == 0)
		check(pthread_cond_signal(&exclusiveCondition), "pthread_cond_signal");
}

void SyncObject::unlock(Sync *sync, LockType type)
{
#if defined TRACE_SYNC_OBJECTS && defined USE_FALCON_SYNC_HANDLER
	SyncHandler *syncHandler = findFalconSyncHandler();
	if (sync && syncHandler)
		syncHandler->delLock(this);
#endif

	check(pthread_mutex_lock(&mutex), "pthread_mutex_lock");
	releaseLock(type);
	check(pthread_mutex_unlock(&mutex), "pthread_mutex_unlock");
	DEBUG_FREEZE;
}

void SyncObject::unlock(void)
{
	check(pthread_mutex_lock(&mutex), "pthread_mutex_lock");
	releaseLock((lockState < 0) ? Exclusive : Shared);
	check(pthread_mutex_unlock(&mutex), "pthread_mutex_unlock");
}

void SyncObject::releaseLock(LockType type)
{
	// Any extra lock taken by the exclusive owner, of either type, goes first

	if (monitorCount)
		{
		--monitorCount;

		return;
		}

	if (type == Shared)
		{
		ASSERT(lockState > 0);
		--lockState;
		}
	else
		{
		ASSERT(lockState == -1);
		exclusiveThread = NULL;
		lockState = 0;
		}

	if (lockState == 0)
		wakeWaiters();
}

void SyncObject::downGrade(LockType type)
{
	check(pthread_mutex_lock(&mutex), "pthread_mutex_lock");
	ASSERT(monitorCount == 0);
	ASSERT(type == Shared);
	ASSERT(lockState == -1);
	exclusiveThread = NULL;
	lockState = 1;
	wakeWaiters();
	check(pthread_mutex_unlock(&mutex), "pthread_mutex_unlock");
	DEBUG_FREEZE;
}

bool SyncObject::isLocked()
{
	return lockState != 0;
}

int SyncObject::getState(void)
{
	return lockState;
}

void SyncObject::validate(LockType lockType)
{
	switch (lockType)
		{
		case None:
			ASSERT (lockState == 0);
			break;
		
		case Shared:
			ASSERT (lockState > 0);
			break;
		
		case Exclusive:
			ASSERT (lockState == -1);
			break;
		
		case Invalid:
			break;
		}
}

bool SyncObject::ourExclusiveLock(void)
{
	if (lockState != -1)
		return false;

	return exclusiveThread == Thread::getThread("SyncObject::ourExclusiveLock");
}

void SyncObject::findLocks(LinkedList &threads, LinkedList &syncObjects)
{
}

void SyncObject::print()
{
	LOG_DEBUG ("  SyncObject %p: state %d, monitor %d, waiters %d shared, %d exclusive\n",
				this, lockState, monitorCount, sharedWaiters, exclusiveWaiters);

	if (exclusiveThread)
		exclusiveThread->print ("    Exclusive thread");
}

void SyncObject::analyze(Stream* stream)
{
#ifdef TRACE_SYNC_OBJECTS
	SyncObject *syncObject;
	stream->format("Where\tShares\tExclusives\tWaits\tAverage Queue\n");
	
	for (int n = 1; n < MAX_SYNC_OBJECTS; ++n)
		if ( (syncObject = syncObjects[n]) && syncObject->location)
			stream->format("%s\t%d\t%d\t%d\t%d\t\n",
					syncObject->location,
					syncObject->sharedCount,
					syncObject->exclusiveCount,
					syncObject->waitCount,
					(syncObject->waitCount) ? syncObject->queueLength / syncObject->waitCount : 0);
#endif
}

void SyncObject::dump(void)
{
#ifdef TRACE_SYNC_OBJECTS
	FILE *out = fopen("SyncObject.dat", "w");
	
	if (!out)
		return;
		
	fprintf(out, "Where\tShares\tExclusives\tWaits\tAverage Queue\n");
	SyncObject *syncObject;
	
	for (int n = 1; n < MAX_SYNC_OBJECTS; ++n)
		if ( (syncObject = syncObjects[n]) )
			{
			const char *name = (syncObject->name) ? syncObject->name : syncObject->location;
			
			if (name)
				fprintf(out, "%s\t%d\t%d\t%d\t%d\t\n",
						name,
						syncObject->sharedCount,
						syncObject->exclusiveCount,
						syncObject->waitCount,
						(syncObject->waitCount) ? syncObject->queueLength / syncObject->waitCount : 0);

			syncObject->sharedCount = 0;
			syncObject->exclusiveCount = 0;
			syncObject->waitCount = 0;
			syncObject->queueLength = 0;
			}
	
	fclose(out);
#endif
}

void SyncObject::getSyncInfo(InfoTable* infoTable)
{
	SyncObject *syncObject;
	
	for (int index = 1; index < MAX_SYNC_OBJECTS; ++index)
		if ( (syncObject = syncObjects[index]) && syncObject->location)
			{
			int n = 0;
			infoTable->putString(n++, syncObject->location);
			infoTable->putInt(n++, syncObject->sharedCount);
			infoTable->putInt(n++, syncObject->exclusiveCount);
			infoTable->putInt(n++, syncObject->waitCount);
			int queueLength = (syncObject->waitCount) ? syncObject->queueLength / syncObject->waitCount : 0;
			infoTable->putInt(n++, queueLength);
			infoTable->putRecord();
			}
}

void SyncObject::setName(const char* string)
{
#ifdef TRACE_SYNC_OBJECTS
	name = string;
#endif
}

const char*	SyncObject::getName(void)
{
#ifdef TRACE_SYNC_OBJECTS
	return name;
#else
	return NULL;
#endif
}

const char*	SyncObject::getLocation(void)
{
#ifdef TRACE_SYNC_OBJECTS
	return location;
#else
	return NULL;
#endif
}

void SyncObject::timedout(int timeout)
{
	throw SQLError(LOCK_TIMEOUT, "lock timed out after %d milliseconds\n", timeout);
}

int SyncObject::getCollisionCount(void)
{
	return collisionCount;
}

} // namespace Nfs

#endif // PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 0

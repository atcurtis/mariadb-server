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
	SyncObject is a shared / exclusive lock, made of a pthread_rwlock_t and what
	Falcon needs besides:

	- The exclusive owner can lock again, either shared or exclusive. We remember
	  the owner, and count the extra locks.
	- A thread can take a shared lock which it already holds, so a waiting writer
	  must not hold up new readers. This is how glibc behaves by default.
	  Where writers go first, this can deadlock.
	- An exclusive lock can be downgraded to shared. Another thread may get the
	  lock in between, so the caller must be able to cope with that.

	A lock must be released by the thread which took it. Use SyncSignal where
	that is not so.
*/

#include "Engine.h"
#if PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 0

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <time.h>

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

#define BUMP(counter)			INTERLOCKED_INCREMENT(counter)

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
	pthread_rwlockattr_t attributes;
	check(pthread_rwlockattr_init(&attributes), "pthread_rwlockattr_init");

#ifdef __GLIBC__
	check(pthread_rwlockattr_setkind_np(&attributes, PTHREAD_RWLOCK_PREFER_READER_NP), "pthread_rwlockattr_setkind_np");
#endif

	check(pthread_rwlock_init(&rwlock, &attributes), "pthread_rwlock_init");
	pthread_rwlockattr_destroy(&attributes);
	monitorCount = 0;
	waiters = 0;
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
	ASSERT(getState() == 0);

#ifdef TRACE_SYNC_OBJECTS
	if (objectId < MAX_SYNC_OBJECTS)
		syncObjects[objectId] = NULL;
#endif

	pthread_rwlock_destroy(&rwlock);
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

	// Only we can have set exclusiveThread to our thread, so it is safe to look
	// at it before we have the lock

	Thread *thread = NULL;

	if (type == Exclusive || exclusiveThread)
		thread = Thread::getThread("SyncObject::lock");

	if (type == Shared)
		BUMP(sharedCount);
	else
		BUMP(exclusiveCount);

	if (thread && exclusiveThread == thread)
		{
		++monitorCount;

		return;
		}

	int ret = (type == Shared) ? pthread_rwlock_tryrdlock(&rwlock) : pthread_rwlock_trywrlock(&rwlock);

	if (ret == EBUSY)
		wait(type, timeout);
	else
		check(ret, "pthread_rwlock_trylock");

	if (type == Exclusive)
		exclusiveThread = thread;

	DEBUG_FREEZE;
}

// Wait for the lock and take it. Throw an exception after the timeout, if there is one.

void SyncObject::wait(LockType type, int timeout)
{
	int ret;
	INTERLOCKED_INCREMENT(waiters);
	BUMP(waitCount);
	BUMP(collisionCount);

#ifdef TRACE_SYNC_OBJECTS
	INTERLOCKED_ADD(&queueLength, waiters);
#endif

	if (timeout)
		{
		struct timespec limit;
		getTimeLimit(&limit, timeout);
		ret = (type == Shared) ? pthread_rwlock_timedrdlock(&rwlock, &limit) : pthread_rwlock_timedwrlock(&rwlock, &limit);
		}
	else
		ret = (type == Shared) ? pthread_rwlock_rdlock(&rwlock) : pthread_rwlock_wrlock(&rwlock);

	INTERLOCKED_DECREMENT(waiters);

	if (ret == ETIMEDOUT)
		timedout(timeout);

	check(ret, "pthread_rwlock_lock");
}

void SyncObject::getTimeLimit(struct timespec *limit, int timeout)
{
	check(clock_gettime(CLOCK_REALTIME, limit), "clock_gettime");
	int64 nanos = (int64) limit->tv_nsec + (int64) timeout * 1000000;
	limit->tv_sec += nanos / 1000000000;
	limit->tv_nsec = nanos % 1000000000;
}

void SyncObject::unlock(Sync *sync, LockType type)
{
#if defined TRACE_SYNC_OBJECTS && defined USE_FALCON_SYNC_HANDLER
	SyncHandler *syncHandler = findFalconSyncHandler();
	if (sync && syncHandler)
		syncHandler->delLock(this);
#endif

	// Any extra lock taken by the exclusive owner, of either type, goes first

	if (monitorCount)
		{
		--monitorCount;

		return;
		}

	if (type == Shared)
		ASSERT(!exclusiveThread);
	else
		{
		ASSERT(ourExclusiveLock());
		exclusiveThread = NULL;
		}

	check(pthread_rwlock_unlock(&rwlock), "pthread_rwlock_unlock");
	DEBUG_FREEZE;
}

void SyncObject::unlock(void)
{
	unlock(NULL, (exclusiveThread) ? Exclusive : Shared);
}

void SyncObject::downGrade(LockType type)
{
	ASSERT(monitorCount == 0);
	ASSERT(type == Shared);
	ASSERT(ourExclusiveLock());
	exclusiveThread = NULL;
	check(pthread_rwlock_unlock(&rwlock), "pthread_rwlock_unlock");
	check(pthread_rwlock_rdlock(&rwlock), "pthread_rwlock_rdlock");
	DEBUG_FREEZE;
}

bool SyncObject::isLocked()
{
	return getState() != 0;
}

// Return -1 if the lock is exclusive, 0 if it is free, or 1 if it is shared. Unless
// we hold the lock, this may no longer be true when the caller looks at it.

int SyncObject::getState(void)
{
	if (exclusiveThread)
		return -1;

	if (pthread_rwlock_trywrlock(&rwlock) == 0)
		{
		pthread_rwlock_unlock(&rwlock);

		return 0;
		}

	return (exclusiveThread) ? -1 : 1;
}

void SyncObject::validate(LockType lockType)
{
	switch (lockType)
		{
		case None:
			ASSERT (getState() == 0);
			break;
		
		case Shared:
			ASSERT (getState() > 0);
			break;
		
		case Exclusive:
			ASSERT (getState() == -1);
			break;
		
		case Invalid:
			break;
		}
}

bool SyncObject::ourExclusiveLock(void)
{
	return exclusiveThread && exclusiveThread == Thread::getThread("SyncObject::ourExclusiveLock");
}

void SyncObject::findLocks(LinkedList &threads, LinkedList &syncObjects)
{
}

void SyncObject::print()
{
	LOG_DEBUG ("  SyncObject %p: state %d, monitor %d, waiters %d\n",
				this, getState(), monitorCount, waiters);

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

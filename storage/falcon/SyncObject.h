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

// SyncObject.h: interface for the SyncObject class.
//
//////////////////////////////////////////////////////////////////////

#if !defined(AFX_SYNCOBJECT_H__59333A53_BC53_11D2_AB5E_0000C01D2301__INCLUDED_)
#define AFX_SYNCOBJECT_H__59333A53_BC53_11D2_AB5E_0000C01D2301__INCLUDED_

#if PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 0

#if _MSC_VER >= 1000
#pragma once
#endif // _MSC_VER >= 1000

#include "SynchronizationObject.h"

#if !defined(INTERLOCK_TYPE) && defined(_WIN32)
#define INTERLOCK_TYPE	long
#elif !defined(INTERLOCK_TYPE)
#define INTERLOCK_TYPE	int
#endif

#ifdef POSIX_THREADS
#include <pthread.h>
#endif

#ifdef SOLARIS_MT
#include <sys/mutex.h>
#include <thread.h>
#endif

#include "Mutex.h"

#define TRACE_SYNC_OBJECTS

namespace Nfs {

class SyncObject;
class Sync;
class Thread;
class LinkedList;
class Stream;
class InfoTable;

class SyncObject : public SynchronizationObject
{
public:
	SyncObject();
	virtual ~SyncObject();
	void			lockMutex(void); // used in SerialLog.cpp
	void			unlockMutex(void); // used in SerialLog.cpp
	virtual void	lock (Sync *sync, LockType type, int timeout = 0);
	virtual void	unlock (Sync *sync, LockType type);
	void		unlock(void);
	void		downGrade (LockType type);
	bool		ourExclusiveLock(void); // used in Transaction.cpp
	inline Thread*	getExclusiveThread()
		{ return exclusiveThread; };

#ifdef TRACE_SYNC_OBJECTS
	void		setName(const char* name);
	const char*	getName(void);
	int			getCollisionCount(void);
	const char*	getLocation(void);

	// getSyncInfo() is used in StorageHandler.cpp for debugging
	static void		getSyncInfo(InfoTable* infoTable);

	// analyze() and dump() are used in Database.cpp for debugging
	static void		analyze(Stream* stream);
	static void		dump(void);
#else // TRACE_SYNC_OBJECTS
	inline void		setName(const char* name) {};

	// getSyncInfo() is used in StorageHandler.cpp for debugging
	static void		getSyncInfo(InfoTable* infoTable) {};

	// analyze() and dump() are used in Database.cpp for debugging
	static void		analyze(Stream* stream) {};
	static void		dump(void) {};
#endif // TRACE_SYNC_OBJECTS

protected:
	Mutex					mutex;

private:
	void		print();
	void		stalled(Thread *thread);
	void		printEvents(int level);
	void		postEvent (Thread *thread, const char *what, Thread *granting);
	bool		isLocked();
	void		sysServiceFailed(const char* server, int code);
	void		bumpWaiters(int delta);
	void		grantLocks(void);
	int			getState(void);
	void		validate(LockType lockType);
	void		frequentStaller(Thread *thread, Sync *sync);
	void		timedout(int timeout);
	void		backoff(Thread* thread);

	virtual void	findLocks (LinkedList &threads, LinkedList& syncObjects);

	void			wait(LockType type, Thread *thread, Sync *sync, int timeout);

	int32					monitorCount;
	Thread					*volatile queue;
	Thread					*volatile exclusiveThread;
	volatile INTERLOCK_TYPE	readers;
	volatile INTERLOCK_TYPE	waiters;
	volatile INTERLOCK_TYPE	lockState;
	int						stalls;

#ifdef TRACE_SYNC_OBJECTS
	int					objectId;
	INTERLOCK_TYPE		sharedCount;
	INTERLOCK_TYPE		collisionCount;
	int					exclusiveCount;
	int					waitCount;
	int					queueLength;
	const char*			location;
	const char*			name;
#endif
};
} // namespace Nfs

#else // PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 0

/*********************************************************************/
/*********************************************************************/
#  if PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1

#include "SynchronizationObject.h"
#include "Mutex.h"
#include "atomicfast.h"
namespace Nfs {

class Thread;
class InfoTable;

#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
// MAX_HISTORY defines a ring buffer, (0x01 << 5) --> 32 slots
#  define MAX_HISTORY (0x01 << 6)
#  define HISTORY_MASK (MAX_HISTORY - 1)
typedef struct _sync_history_s {
	char	whatFunction;
	const char*	callerLocation;
	Thread *callerThread;
#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
	Thread *exclusiveThread;
	Thread *waitingThread;
	int shareCount;
	int activeCount;
	LockType lType;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 2
} sync_history_t;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

class SyncObject : public SynchronizationObject
{
public:
					SyncObject();
	virtual			~SyncObject();
	void			lockMutex(void); // used in SerialLog.cpp
	void			unlockMutex(void); // used in SerialLog.cpp
	virtual void	lock(Sync *curSync, LockType lType, int timeOutMiliSeconds=0);
	void 			downGrade(LockType lType);
	void			unlock(Sync *curSync, LockType lType);
	// unlock(void) is used in SerialLog near line 1566
	void 			unlock(void);

	bool 			ourExclusiveLock(void); // used in Transaction.cpp
	inline Thread*	getExclusiveThread(void)
		{ return ExclusiveThread; };

#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	void 			setName(const char* string);
	const char*		getName(void);
	const char*		getLocation(void);
#else // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	inline void 	setName(const char* string) {};
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1

	// getSyncInfo() is used in StorageHandler.cpp for debugging
	static void 	getSyncInfo(InfoTable* infoTable) {};

	// analyze() and dump() are used in Database.cpp for debugging
	static void 	analyze(Stream* stream) {};
	static void		dump(void) {};

#ifdef TRACE_SYNC_OBJECTS
	int 			getCollisionCount(void);
#endif // TRACE_SYNC_OBJECTS
#if PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0
	void ignoreThreadTracking(void);
#endif // PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0

private:
	virtual void 	findLocks (LinkedList &threads, LinkedList &syncObjects);
	inline int 		lockShared(Thread *curThread, Sync *curSync);
	inline int 		lockExclusive(Thread *curThread, Sync *curSync);
	int 		lockSharedContended(Thread *curThread, Sync *curSync, int timeOutMiliSeconds);
	int 		lockExclusiveContended(Thread *curThread, Sync *curSync, int timeOutMiliSeconds);
	void 		grantNextLock(Thread *curThread, LockType allowed);
	void 		appendToQueue(Sync *curSync, LockType lType, Thread *curThread);
	void 		prefixToQueue(Sync *curSync, LockType lType, Thread *curThread);
	void 		removeFromQueue(Thread *curThread);


protected: // some protection
	Mutex			queueMutex;
	atomicfast_t		threadsSharing;

private: // maximum protection
	Thread			*ExclusiveThread;
	int				ExclusiveRepeat;
	Thread			*waitingQueue;
#if PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0
	int				ThreadLockTracking;
#endif // PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0

#if PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0 && PERFORMANCE_TREE_SYNC_OBJECT_TRACK_SPIN_EFFECTIVENESS == 1
	atomicfast_t			SpinSuccessShared;
	atomicfast_t			SpinLoopsShared;
	atomicfast_t			SpinSuccessExclusive;
	atomicfast_t			SpinLoopsExclusive;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN > 0 && PERFORMANCE_TREE_SYNC_OBJECT_TRACK_SPIN_EFFECTIVENESS == 1

#if PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1
	atomicfast_t			sharedCallCount;
	atomicfast_t			exclusiveCallCount;
	atomicfast_t			waitCallCount;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1

#if PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1 || defined(TRACE_SYNC_OBJECTS)
	atomicfast_t			collisionCallCount;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1 || defined(TRACE_SYNC_OBJECTS)

#if PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
	char*			givenName;
protected: // some protection
	atomicfast_t			curHistSlot;
	sync_history_t	HistoryArray[MAX_HISTORY];
#endif // PERFORMANCE_TREE_SYNC_OBJECT_DEBUG >= 1
#if PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1
protected: // some protection
	atomicfast_t			activeCount;
#endif // PERFORMANCE_TREE_SYNC_OBJECT_STATS >= 1
};
} // namespace Nfs

#  else // PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1
#    error No Sync Object Implementation Chosen
#  endif // PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1
#endif // PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 0

#endif // !defined(AFX_SYNCOBJECT_H__59333A53_BC53_11D2_AB5E_0000C01D2301__INCLUDED_)

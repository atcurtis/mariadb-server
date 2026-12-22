/* Copyright (C) 2007 MySQL AB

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

#include <memory.h>
#include "Engine.h"
#include "PriorityScheduler.h"
#include "Sync.h"
#include "Thread.h"

namespace Nfs {

PriorityScheduler::PriorityScheduler(void) : mutex("PriorityScheduler::mutex")
{
	currentPriority = 0;
	memset(waitingThreads, 0, sizeof(waitingThreads));
#if PERFORMANCE_TREE_PRIORITY_VERSION == 1
	for (int prioLoop = 0; prioLoop < PRIORITY_MAX; prioLoop ++)
		{
		atomicfast_set(&(active[prioLoop]),0);
		reserveAllowed[prioLoop] = 8;
		}
#else // PERFORMANCE_TREE_PRIORITY_VERSION == 1
	count = 0;
#endif // PERFORMANCE_TREE_PRIORITY_VERSION == 1
}

PriorityScheduler::~PriorityScheduler(void)
{
#if PERFORMANCE_TREE_PRIORITY_VERSION == 1
	for (int prioLoop = 0; prioLoop < PRIORITY_MAX; prioLoop ++)
		{
		ASSERT(atomicfast_read(&active[prioLoop]) == 0);
		ASSERT(waitingThreads[prioLoop] == NULL);
		}
#endif // PERFORMANCE_TREE_PRIORITY_VERSION == 1
}

#if PERFORMANCE_TREE_PRIORITY_VERSION == 1
void PriorityScheduler::QueueAdd(Thread *curThread, int priority)
{
	Sync lockPriority(&mutex, "PriorityScheduler::QueueAdd");

	lockPriority.lock(Exclusive);
	curThread->queue = waitingThreads[priority];
	waitingThreads[priority] = curThread;
	lockPriority.unlock();
}

void PriorityScheduler::QueueRemove(Thread *curThread, int priority)
{
	Sync lockPriority(&mutex, "PriorityScheduler::QueueRemove");
	Thread *thread;

	lockPriority.lock(Exclusive);
	if (waitingThreads[priority] == curThread) {
		waitingThreads[priority] = waitingThreads[priority]->queue;
	} else {
		for (thread = waitingThreads[priority]; thread != NULL; thread = thread->queue) {
			if (thread->queue == curThread) {
				thread->queue = curThread->queue;
				break;
			}
		}
	}
	lockPriority.unlock();
	curThread->queue = NULL;
}

int PriorityScheduler::WakeOldest(int priority)
{
	Sync lockPriority(&mutex, "PriorityScheduler::WakeOldest");
	Thread *lastThread;
	int Count=0;

	lockPriority.lock(Exclusive);
	if (waitingThreads[priority] != NULL) {
		for (lastThread = waitingThreads[priority]; lastThread->queue != NULL; lastThread = lastThread->queue) {
		}
		lastThread->wake();
		Count ++;
	}
	lockPriority.unlock();
	return(Count);
}

int PriorityScheduler::WakeAll(int priority)
{
	Sync lockPriority(&mutex, "PriorityScheduler::WakeAll");
	Thread *thread;
	int Count=0;

	lockPriority.lock(Exclusive);
	for (thread = waitingThreads[priority]; thread != NULL && thread->queue != NULL; thread = thread->queue) {
		thread->wake();
		Count ++;
	}
	lockPriority.unlock();
	return(Count);
}
#endif // PERFORMANCE_TREE_PRIORITY_VERSION == 1

void PriorityScheduler::schedule(int priority)
{
#if PERFORMANCE_TREE_PRIORITY_VERSION == 1
	int distance, threadsAllowed;
	Sync lockPriority(&mutex, "PriorityScheduler::schedule");
	Thread *curThread;

	ASSERT(priority > 0 && priority < PRIORITY_MAX);

	if (priority >= currentPriority)
		{
		atomicfast_inc(&active[priority]);
		if (priority > currentPriority)
			{
			lockPriority.lock(Exclusive);
			currentPriority = MAX(priority,currentPriority);
			lockPriority.unlock();
			}
		return;
		}

	distance = currentPriority - priority;
	// deal with a race condition on the change of currentPriority
	if (distance > 0)
		threadsAllowed = reserveAllowed[priority] / distance;
	else
		threadsAllowed = reserveAllowed[priority];

	if (atomicfast_inc_return(&active[priority]) <= threadsAllowed)
		return;

	curThread = Thread::getThread("PriorityScheduler::schedule");
	curThread->prepareWaitForLock(None);

	// get on queue
	QueueAdd(curThread, priority);

	// check criteria again now that we are on the queue and can receive notifications
	if (priority >= currentPriority)
		{
		if (priority > currentPriority)
			{
			lockPriority.lock(Exclusive);
			currentPriority = MAX(priority,currentPriority);
			lockPriority.unlock();
			}
		QueueRemove(curThread, priority);
		return;
		}

	if ((int)atomicfast_read(&active[priority]) <= threadsAllowed)
		{
		QueueRemove(curThread, priority);
		return;
		}

	if (atomicfast_dec_return(&active[priority]) <= threadsAllowed)
		{
		WakeOldest(priority);
		}

	// now wait our turn
	curThread->sleep();

	atomicfast_inc(&active[priority]);
	QueueRemove(curThread, priority);

#else // PERFORMANCE_TREE_PRIORITY_VERSION == 1
	Sync sync(&mutex, "PriorityScheduler::schedule");
	sync.lock(Exclusive);
	
	if (priority == currentPriority)
		{
		++count;
		
		return;
		}
	
	if (priority > currentPriority)
		{
		currentPriority = priority;
		count = 1;
		
		return;
		}
	
	Thread *thread = Thread::getThread("PriorityScheduler::schedule");
	thread->queue = waitingThreads[priority];
	waitingThreads[priority] = thread;
	thread->wakeupType = None;
	sync.unlock();

	while (thread->wakeupType == None)
		thread->sleep();
#endif // PERFORMANCE_TREE_PRIORITY_VERSION == 1
}

void PriorityScheduler::finished(int priority)
{
#if PERFORMANCE_TREE_PRIORITY_VERSION == 1
	int myCount, distance, threadsAllowed;

	ASSERT(priority > 0 && priority < PRIORITY_MAX);
	ASSERT(atomicfast_read(&active[priority]) > 0);

	myCount = atomicfast_dec_return(&active[priority]);
	if (priority == currentPriority) {
		if (myCount == 0) {
			for (; currentPriority > 0;  --currentPriority) {
				if (waitingThreads[currentPriority] != NULL) {
					if (WakeAll(currentPriority) > 0)
						break;
				} // some thread is waiting at a lower priority
			} // for lower priorities
		} // no more at this priority level
	} // this is the current level
	else {
		distance = currentPriority - priority;
		// deal with a race condition on the change of currentPriority
		if (distance > 0)
			threadsAllowed = reserveAllowed[priority] / distance;
		else
			threadsAllowed = reserveAllowed[priority];

		if (atomicfast_read(&active[priority]) <= threadsAllowed) {
			WakeOldest(priority);
		}
	} // this is NOT the current level

	return;
#else // PERFORMANCE_TREE_PRIORITY_VERSION == 1
	Sync sync(&mutex, "PriorityScheduler::finished");
	sync.lock(Exclusive);
	
	// If this is below the current priority level, ignore it
	
	if (priority < currentPriority)
		return;
	
	// If there are other processes at this priority level, just decrement the count
	
	if (--count > 0)
		return;
	
	for (currentPriority = PRIORITY_MAX - 1; currentPriority > 0;  --currentPriority)
		if (waitingThreads[currentPriority])
			{
			count = 0;

			for (Thread *thread; (thread = waitingThreads[currentPriority]);)
				{
				++count;
				waitingThreads[currentPriority] = thread->queue;
				thread->wakeupType = Exclusive;
				thread->wake();
				}
			
			break;
			}			
#endif // PERFORMANCE_TREE_PRIORITY_VERSION == 1
}

} // namespace Nfs

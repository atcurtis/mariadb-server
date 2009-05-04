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

PriorityScheduler::PriorityScheduler(void) : mutex("PriorityScheduler::mutex")
{
	currentPriority = 0;
#if PERFORMANCE_TREE_PRIORITY_VERSION == 1
	for (int prioLoop = 0; prioLoop < PRIORITY_MAX; prioLoop ++)
		atomicfast_set(&(counts[prioLoop]),0);
#else // PERFORMANCE_TREE_PRIORITY_VERSION == 1
	count = 0;
#endif // PERFORMANCE_TREE_PRIORITY_VERSION == 1
	memset(waitingThreads, 0, sizeof(waitingThreads));
}

PriorityScheduler::~PriorityScheduler(void)
{
}

void PriorityScheduler::schedule(int priority)
{
#if PERFORMANCE_TREE_PRIORITY_VERSION == 1
	int distance;
	Sync sync(&mutex, "PriorityScheduler::schedule");

	ASSERT(priority > 0 && priority <= PRIORITY_MAX);
	atomicfast_inc(&counts[priority]);
	if (priority == currentPriority)
		return;

	if (priority > currentPriority)
		{
		sync.lock(Exclusive);
		currentPriority = MAX(priority,currentPriority);
		sync.unlock();
		return;
		}
	Thread *curThread = Thread::getThread("PriorityScheduler::schedule");
	curThread->prepareWaitForLock(None);
	sync.lock(Exclusive);
	curThread->queue = waitingThreads[priority];
	waitingThreads[priority] = curThread;
	sync.unlock();
	distance = currentPriority - priority;
	// deal with a race condition on the change of currentPriority
	if (distance > 0)
		curThread->sleepNano(distance * QUAD_CONSTANT(100) * QUAD_CONSTANT(1000) * QUAD_CONSTANT(1000)); // stall based on how far from the priority

	sync.lock(Exclusive);
	if (waitingThreads[priority] == curThread) {
		waitingThreads[priority] = waitingThreads[priority]->queue;
	} else {
		for (Thread *thread = waitingThreads[priority]; thread != NULL; thread = thread->queue) {
			if (thread->queue == curThread) {
				thread->queue = curThread->queue;
				break;
			}
		}
	}
	sync.unlock();
	curThread->queue = NULL;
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
	ASSERT(priority > 0 && priority <= PRIORITY_MAX);
	if (atomicfast_dec_return(&counts[priority]) == 0)
		{
		Sync sync(&mutex, "PriorityScheduler::schedule");
		sync.lock(Exclusive);
		for (; currentPriority > 0;  --currentPriority)
			{
			if (atomicfast_read(&counts[currentPriority]) != 0)
				{
				for (Thread *thread = waitingThreads[currentPriority]; thread != NULL; thread = thread->queue)
					{
					thread->wake();
					}
				break;
				}
			}
		sync.unlock();
		return;
		}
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

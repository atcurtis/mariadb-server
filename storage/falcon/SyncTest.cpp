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

#include <stdio.h>
#include "Engine.h"
#include "SyncTest.h"
#include "Sync.h"
#include "Thread.h"
#include "Threads.h"
#include "atomicfast.h"

#ifdef _WIN32
#include <windows.h>
#endif // _WIN32

#ifdef _PTHREADS
#include <pthread.h>
#endif // _PTHREADS

namespace Nfs {

typedef struct _call_param_s {
	SyncTest *thisThread;
	int SharedOrExclusive;
} call_param_t;

#ifdef _DEBUG
#undef THIS_FILE
static const char THIS_FILE[]=__FILE__;
#endif

static const int MAX_THREADS    = 16;
static const int TEST_TIME	= 5000;
static call_param_t Params[MAX_THREADS];
static atomicfast_t StartReady;
#ifdef SYNC_TEST_VERIFY_CORRECT
static atomicfast_t ExclNum;
#endif // SYNC_TEST_VERIFY_CORRECT

#ifdef _WIN32
HANDLE startEvent;
static inline void START_ALL(void)
{
	SetEvent (startEvent);
}
static inline int WAIT_FOR_START(void)
{
	int ret = WaitForSingleObject(startEvent, 1000 * 10); // 10 seconds
	if (ret == WAIT_TIMEOUT)
		return(1);
	return(0);
}
#endif // _WIN32

#ifdef _PTHREADS
static pthread_mutex_t StartMutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t StartCondition = PTHREAD_COND_INITIALIZER;
static inline void START_ALL(void)
{
	pthread_cond_broadcast(&StartCondition); // everybody GO
}
static inline int WAIT_FOR_START(void)
{
	pthread_mutex_lock(&StartMutex);
	pthread_cond_wait(&StartCondition, &StartMutex);
	pthread_mutex_unlock(&StartMutex);
	return(0);
}
#endif

static inline void ZERO_START_READY(void)
{
	atomicfast_set(&StartReady, 0);
}
static inline void INC_START_READY(void)
{
	atomicfast_inc(&StartReady);
}
static inline int64 READ_START_READY(void)
{
	int64 Ret;
	Ret = atomicfast_read(&StartReady);
	return(Ret);
}

SyncTest::SyncTest(void) : Thread("SyncTest")
{
	myThreads = NULL;
	myThreadBarn = NULL;
#ifdef _WIN32
	startEvent = CreateEvent (NULL, false, false, NULL);
#endif
}

SyncTest::~SyncTest(void)
{
#ifdef _WIN32
	CloseHandle (startEvent);
#endif
	useCount = 0;
	delete [] myThreads;
	//delete myThreadBarn;
}

void SyncTest::test(void)
{
	if (!myThreads)
		myThreads = new SyncTest[MAX_THREADS];
	
	if (!myThreadBarn)
		myThreadBarn = new Threads(NULL, MAX_THREADS);

	for (int loop = 0; loop < MAX_THREADS; loop++)
		{
		SyncTest *thread = myThreads + loop;
		thread->parent = this;
		Params[loop].thisThread = thread;
		}

	for (int loop=0; loop < MAX_THREADS; loop ++) {
		Params[loop].SharedOrExclusive = 0;
	}
	oneRun("Shared Only");

	for (int loop=0; loop < MAX_THREADS; loop ++) {
		Params[loop].SharedOrExclusive = 0;
	}
	Params[0].SharedOrExclusive = 1;
	oneRun("Single Exclusive");

	for (int loop=0; loop < MAX_THREADS; loop ++) {
		if ((loop % 2) == 0) {
			Params[loop].SharedOrExclusive = 0;
		} else {
			Params[loop].SharedOrExclusive = 1;
		}
	}
	oneRun("50/50-ShFirst");

	for (int loop=0; loop < MAX_THREADS; loop ++) {
		if ((loop % 2) == 1) {
			Params[loop].SharedOrExclusive = 0;
		} else {
			Params[loop].SharedOrExclusive = 1;
		}
	}
	oneRun("50/50-ExFirst");

	for (int loop=0; loop < MAX_THREADS; loop ++) {
		Params[loop].SharedOrExclusive = 1;
	}
	Params[0].SharedOrExclusive = 0;
	oneRun("Single Shared");

	for (int loop=0; loop < MAX_THREADS; loop ++) {
		Params[loop].SharedOrExclusive = 1;
	}
	oneRun("Exclusive Only");

	myThreadBarn->release();
	printf("\nFalcon::SyncTest Complete\n");
	fflush(stdout);
}

void SyncTest::oneRun(const char *const comment)
{
	int grandTotal = 0;
	int loop;

	printf("\n%-14.14s:test time %s mili-seconds\n", comment, (const char *)format(TEST_TIME));
	fflush(stdout);

	//Thread::sleep(5000); // idle for a few moments
	for (int thdcnt = 1; thdcnt <= MAX_THREADS; ++thdcnt)
		{
#ifdef TRACE_SYNC_OBJECTS
		int collisions = syncObject.getCollisionCount();
#endif // TRACE_SYNC_OBJECTS
		st_stop = false;
#ifdef SYNC_TEST_VERIFY_CORRECT
		st_num = 0;
		atomicfast_set(&ExclNum,0);
#endif // SYNC_TEST_VERIFY_CORRECT

		ZERO_START_READY();

		for (loop = 0; loop < thdcnt; loop++)
			{
			myThreadBarn->start("", testThread, &Params[loop]);
			}

		for(;;)
			{
			if (READ_START_READY() == thdcnt)
				{
				break;
				}
			Thread::sleep(100);
			}

		START_ALL();

		Thread::sleep(TEST_TIME);
		st_stop = true;
		myThreadBarn->waitForAll();
		
		// s... -- shared
		// e... -- exclusive
		// b... -- both (shared + exclusive)
		int stot=0, scnt=0, etot=0, ecnt=0, btot=0, bcnt=0;
		int total = 0;

		printf("%-14.14s: Threads %d: Detail:",comment, thdcnt);
		for (int thd = 0; thd < thdcnt; ++thd) {
			total += myThreads[thd].st_count;
			//printf(" thd=%d thdcnt=%d %p [%d]=%p\n", thd,thdcnt, myThreads,thd, &myThreads[thd]);
	//fflush(stdout);
			if (Params[thd].SharedOrExclusive == 0) {
				printf(" %d(S)", myThreads[thd].st_count);
				stot += myThreads[thd].st_count;
				scnt ++;
			} else {
				printf(" %d(E)", myThreads[thd].st_count);
				etot += myThreads[thd].st_count;
				ecnt ++;
			}
		} // for all threads

		if (thdcnt != 1)
			grandTotal += total;

		btot = etot + stot;
		bcnt = ecnt + scnt;
		printf("\n%-14.14s: Threads %d: Summary: Excl=%s/%s=%s Shrd=%s/%s=%s Both=%s/%s=%s\n",
			comment,
			thdcnt,
			(const char *)format(etot),
			(const char *)format(ecnt),
			(const char *)format(ecnt >0? etot/ecnt : 0),
			(const char *)format(stot),
			(const char *)format(scnt),
			(const char *)format(scnt >0? stot/scnt : 0),
			(const char *)format(btot),
			(const char *)format(bcnt),
			(const char *)format(bcnt >0? btot/bcnt : 0));
		
#ifdef TRACE_SYNC_OBJECTS
		printf("%-14.14s: Threads %d: Collisions: %s cycles, %s collisions\n", 
				comment, thdcnt, 
				(const char*) format(total), 
				(const char*) format(syncObject.getCollisionCount() - collisions));
#else // TRACE_SYNC_OBJECTS
		printf("%-14.14s: Threads %d: Collisions: %s cycles, NA collisions\n",
				comment, thdcnt, 
				(const char*) format(total));
#endif // TRACE_SYNC_OBJECTS
		/*** KELLY VERSION
		for (int thd = 0; thd < n; ++thd)
			printf("thread[%d] %s locks\n", thd,
					(const char*) format(myThreads[thd].st_count));
		KELLY VERSION ***/

		}
	
	printf ("%-14.14s: Average cycles (ignoring single thread value) %s\n", comment, (const char*) format(grandTotal / (MAX_THREADS - 1)));
	fflush(stdout);
	myThreadBarn->shutdownAll();
	myThreadBarn->waitForAll();
}

void SyncTest::testThread(void* parameter)
{
	call_param_t *MyParam;

	MyParam = (call_param_t *)parameter;
	if (MyParam->SharedOrExclusive == 0)
		MyParam->thisThread->sharedTestThread();
	else
		MyParam->thisThread->exclusiveTestThread();
}

void SyncTest::sharedTestThread(void)
{
	Sync sync(&parent->syncObject, "SyncTest::sharedTestThread");
	st_count = 0;

	INC_START_READY();
	if (WAIT_FOR_START() != 0) {
		return;
	}

	while (!parent->st_stop)
		{
		++st_count;
		sync.lock(Shared);
#ifdef SYNC_TEST_VERIFY_CORRECT
		ASSERT(parent->st_num == atomicfast_read(&ExclNum));
#endif // SYNC_TEST_VERIFY_CORRECT
		sync.unlock();
		}
}

void SyncTest::exclusiveTestThread(void)
{
	st_count = 0;
	Sync sync(&parent->syncObject, "SyncTest::exclusiveTestThread");

	INC_START_READY();
	if (WAIT_FOR_START() != 0) {
		return;
	}

	while (!parent->st_stop)
		{
		++st_count;
		sync.lock(Exclusive);
#ifdef SYNC_TEST_VERIFY_CORRECT
		// the order of these increments is important
		atomicfast_inc(&ExclNum);
		parent->st_num ++;
#endif // SYNC_TEST_VERIFY_CORRECT
		sync.unlock();
		}
}

JString SyncTest::format(long num)
{
	char temp[32];
	long number = num;
	char *p = temp + sizeof(temp);
	*--p = 0;
	
	if (number == 0)
		{
		*--p = '0';
		
		return p;
		}
	
	bool neg = false;
	
	if (number < 0)
		{
		neg = true;
		number = -number;
		}
		
	for (int n = 1; number; ++n)
		{
		*--p = (char) (number % 10) + '0';
		number /= 10;
				
		if (number && (n % 3 == 0))
			*--p = ',';
		}
	
	if (neg)
		*--p = '-';
		
	return JString(p);
}

} // namespace Nfs

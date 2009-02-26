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
#include <pthread.h>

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
static pthread_mutex_t StartMutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t StartCondition = PTHREAD_COND_INITIALIZER;
static int StartReady;

SyncTest::SyncTest(void) : Thread("SyncTest")
{
	myThreads = NULL;
	myThreadBarn = NULL;
}

SyncTest::~SyncTest(void)
{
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
		pthread_mutex_lock(&StartMutex);
		StartReady = 0;
		pthread_mutex_unlock(&StartMutex);
		
		for (loop = 0; loop < thdcnt; loop++)
			{
			myThreadBarn->start("", testThread, &Params[loop]);
			}

		for(;;)
			{
			pthread_mutex_lock(&StartMutex);
			if (StartReady == thdcnt)
				{
				pthread_mutex_unlock(&StartMutex);
				break;
				}
			pthread_mutex_unlock(&StartMutex);
			Thread::sleep(100);
			}

		pthread_cond_broadcast(&StartCondition); // everybody GO

		Thread::sleep(TEST_TIME);
		st_stop = true;
		myThreadBarn->waitForAll();
		
		// s... -- shared
		// e... -- exclusive
		// b... -- both (shared + exclusive)
		int stot=0, scnt=0, etot=0, ecnt=0, btot=0, bcnt=0;
		int total = 0;

		printf("%-14.14s: Detail:",comment);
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
		printf("\n%-14.14s: Threads %d: Excl=%s/%s=%s Shrd=%s/%s=%s Both=%s/%s=%s\n",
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
		printf("%-14.14s: %d Threads, %s cycles, %s collisions\n", 
				comment, thdcnt, 
				(const char*) format(total), 
				(const char*) format(syncObject.getCollisionCount() - collisions));
#else // TRACE_SYNC_OBJECTS
		printf("%-14.14s: %d Threads, %s cycles, NA collisions\n",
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
	
	pthread_mutex_lock(&StartMutex);
	StartReady ++;
	pthread_cond_wait(&StartCondition, &StartMutex);
	pthread_mutex_unlock(&StartMutex);
	
	while (!parent->st_stop)
		{
		++st_count;
		sync.lock(Shared);
		sync.unlock();
		}
}

void SyncTest::exclusiveTestThread(void)
{
	st_count = 0;
	Sync sync(&parent->syncObject, "SyncTest::exclusiveTestThread");
	
	pthread_mutex_lock(&StartMutex);
	StartReady ++;
	pthread_cond_wait(&StartCondition, &StartMutex);
	pthread_mutex_unlock(&StartMutex);

	while (!parent->st_stop)
		{
		++st_count;
		sync.lock(Exclusive);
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

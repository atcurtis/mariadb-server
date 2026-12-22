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

// Synchronize.cpp: implementation of the Synchronize class.
//
//////////////////////////////////////////////////////////////////////

#include <stdio.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/time.h>
#endif

#ifdef _PTHREADS
#include <unistd.h>
#include <pthread.h>
#include <errno.h>
#endif

#include "Engine.h"
#include "Synchronize.h"
#include "Interlock.h"
#include "Mutex.h"

#ifdef FALCONDB
#include "Log.h"
#define CHECK_RET(text,code)	if (ret) Error::error (text,code)
#else
#define CHECK_RET(text,code)	
#endif

namespace Nfs {

#ifdef SYNCHRONIZE_FREEZE
INTERLOCK_TYPE synchronizeFreeze;
#endif

#define NANO		QUAD_CONSTANT(1000000000)
#define MICRO		1000000

extern "C" int64 my_getsystime();
/*********************************************************************/
/*********************************************************************/
/*********************************************************************/

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

Synchronize::Synchronize()
{
	shutdownInProgress = false;
	sleeping = false;
	wakeup = 0;

#ifdef _WIN32
	event = CreateEvent (NULL, false, false, NULL);
#endif

#ifdef _PTHREADS
	//pthread_mutexattr_t attr = PTHREAD_MUTEX_FAST_NP;
	//int ret = 
	pthread_mutex_init (&mutex, NULL);
	pthread_cond_init (&condition, NULL);
#endif
}

Synchronize::~Synchronize()
{
#ifdef _WIN32
	CloseHandle (event);
#endif

#ifdef _PTHREADS
	int ret = pthread_mutex_destroy (&mutex);
	ret = pthread_cond_destroy (&condition);
#endif
}


void Synchronize::sleep()
{
#ifdef _WIN32
#ifdef _DEBUG

	for (;;)
		{
		sleeping = true;
		int n = WaitForSingleObject (event, 10000);
		sleeping = false;
		
		if (n != WAIT_TIMEOUT)
			{
			DEBUG_FREEZE;
			
			return;
			}
		}
#else
	sleeping = true;
	sleep (INFINITE);
	sleeping = false;
#endif
#endif

#ifdef _PTHREADS
	int ret = pthread_mutex_lock (&mutex);
	CHECK_RET ("pthread_mutex_lock failed, errno %d", errno);
	sleeping = true;

	while (wakeup == 0)
		pthread_cond_wait (&condition, &mutex);

	sleeping = false;
	wakeup = 0;
	ret = pthread_mutex_unlock (&mutex);
	CHECK_RET ("pthread_mutex_unlock failed, errno %d", errno);
#endif

	DEBUG_FREEZE;
}

bool Synchronize::sleep(int milliseconds)
{
	return sleep(milliseconds, NULL);
}

bool Synchronize::sleep(int milliseconds, Mutex *callersMutex)
{

#ifdef _WIN32
	sleeping = true;
	if (callersMutex)
		callersMutex->release();
		
	int n = WaitForSingleObject(event, milliseconds);
	
	if (callersMutex)
		callersMutex->lock();
		
	sleeping = false;
	DEBUG_FREEZE;

	return n != WAIT_TIMEOUT;
#endif

#ifdef _PTHREADS
	int ret = pthread_mutex_lock (&mutex);
	CHECK_RET("pthread_mutex_lock failed, errno %d", errno);
	sleeping = true;
	
	if (callersMutex)
		callersMutex->release();
		
	struct timespec nanoTime;

#if _POSIX_TIMERS > 0
	ret = clock_gettime(CLOCK_REALTIME, &nanoTime);
	CHECK_RET("clock_gettime failed, errno %d", errno);
	int64 start = nanoTime.tv_sec * NANO + nanoTime.tv_nsec;
	int64 nanos = nanoTime.tv_nsec + (int64) milliseconds * 1000ULL * 1000ULL;
	nanoTime.tv_sec += nanos / NANO;
	nanoTime.tv_nsec = nanos % NANO;
#else
	int64 start = my_getsystime();
	int64 ticks = start + (milliseconds * 10ULL * 1000ULL);
	nanoTime.tv_sec = ticks / (NANO/100ULL);
	nanoTime.tv_nsec = (ticks % (NANO/100ULL)) * 100ULL;
#endif

	while (wakeup == 0)
		{
		ret = pthread_cond_timedwait(&condition, &mutex, &nanoTime);
		
		if (ret == ETIMEDOUT)
			{
#if _POSIX_TIMERS > 0
			clock_gettime(CLOCK_REALTIME, &nanoTime);
			int64 delta = (int64) nanoTime.tv_sec * NANO + nanoTime.tv_nsec - start;
			int millis = delta / (1000ULL * 1000ULL);
#else
			int64 delta = my_getsystime() - start;
			int millis = delta / (10ULL * 1000ULL);
#endif

			if (millis < milliseconds)
				Log::debug("Timeout after %d milliseconds (expected %d)\n", millis, milliseconds);
				
			break;
			}
			
		if (wakeup == 0)
#ifdef FALCONDB
			Log::debug ("Synchronize::sleep(milliseconds): unexpected wakeup, ret %d\n", ret);
#else
			printf ("Synchronize::sleep(milliseconds): unexpected wakeup, ret %d\n", ret);
#endif
		}


	sleeping = false;
	wakeup = 0;
	pthread_mutex_unlock(&mutex);
	
	if (callersMutex)
		callersMutex->lock();

	DEBUG_FREEZE;

	return ret != ETIMEDOUT;
#endif
}

/*********************************************************************/
int64 Synchronize::sleepNano(int64 waitNanoSecs)
{
#ifdef _WIN32
	int ret;
	int64 waitMiliSecs, nanoRemaining, startSysTime;

	sleeping = true;
	startSysTime = my_getsystime();

	waitMiliSecs = waitNanoSecs / (QUAD_CONSTANT(1000) * QUAD_CONSTANT(1000));
	if ((waitNanoSecs > 0) && (waitMiliSecs == 0))
		waitMiliSecs = 1;

	ret = WaitForSingleObject(event, (DWORD)waitMiliSecs);

	sleeping = false;

	if (ret == WAIT_TIMEOUT) {
		nanoRemaining = 0;
	} else {
		nanoRemaining = (my_getsystime() - startSysTime) * QUAD_CONSTANT(100);
		if (nanoRemaining <= 0) {
			nanoRemaining = 1;
		}
	}

	return nanoRemaining;
#endif // _WIN32

#ifdef _PTHREADS
	struct timespec timeOutTime;
	int64 nanoRemaining;
	int ret;
#if _POSIX_TIMERS > 0
	struct timespec startTime;
#else // _POSIX_TIMERS > 0
	int64 waitMiliSecs, start, ticks, delta;
#endif // _POSIX_TIMERS > 0

#if _POSIX_TIMERS > 0
	ret = clock_gettime(CLOCK_REALTIME, &startTime);
	CHECK_RET("clock_gettime failed, errno %d", errno);

	timeOutTime.tv_sec = startTime.tv_sec;
	// use compare and subtract loop instead of of mod/div as the most
	// common timeout is in mili seconds and the loop will NOT execute
	// a few rounds of compare/sub are faster than a single mod (or div) operation
	{
		int64 nanoTimeOut;
		nanoTimeOut = (int64)startTime.tv_nsec + waitNanoSecs;
		while (nanoTimeOut >= NANO) {
			timeOutTime.tv_sec ++;
			nanoTimeOut -= NANO;
		}
		timeOutTime.tv_nsec = nanoTimeOut;
	}
#else // _POSIX_TIMERS > 0
	waitMiliSecs = waitNanoSecs / (QUAD_CONSTANT(1000) * QUAD_CONSTANT(1000));
	if ((waitNanoSecs > 0) && (waitMiliSecs == 0))
		waitMiliSecs = 1; // rounded up to 1 milisecond
	start = my_getsystime();
	ticks = start + (waitMiliSecs * QUAD_CONSTANT(10) * QUAD_CONSTANT(1000));
	timeOutTime.tv_sec = ticks / (NANO/QUAD_CONSTANT(100));
	timeOutTime.tv_nsec = (ticks % (NANO/QUAD_CONSTANT(100))) * QUAD_CONSTANT(100);
#endif // _POSIX_TIMERS > 0

	ret = pthread_mutex_lock (&mutex);
	CHECK_RET("pthread_mutex_lock failed, errno %d", errno);
	sleeping = true;

	while (wakeup == 0) {
		ret = pthread_cond_timedwait(&condition, &mutex, &timeOutTime);
		// we are done waiting
		if ((wakeup != 0) || (ret == ETIMEDOUT))
			break;
		Log::debug ("Synchronize::sleepNano(): spurious wakeup, ret=%d\n", ret);
	} // while !wakeup

	sleeping = false;
	pthread_mutex_unlock(&mutex);

	// evaluate what happened and calculate the amount of time remaining
	if (wakeup != 0) { // unprotected read is OK here
#if _POSIX_TIMERS > 0
		struct timespec curTime;
		int64 nanoElapsed;

		clock_gettime(CLOCK_REALTIME, &curTime);
		nanoElapsed = ((int64)curTime.tv_sec - (int64)startTime.tv_sec) * NANO + curTime.tv_nsec - startTime.tv_nsec;
		nanoRemaining = waitNanoSecs - nanoElapsed;
#else // _POSIX_TIMERS > 0
		int64 nanoElapsed;
		delta = my_getsystime() - start;
		nanoElapsed = delta / (QUAD_CONSTANT(10) * QUAD_CONSTANT(1000));
		nanoRemaining = waitNanoSecs - nanoElapsed;
#endif // _POSIX_TIMERS > 0
		if (nanoRemaining <= 0) {
			nanoRemaining = 1;
		}
	} else {
		nanoRemaining = 0;
	}

	return(nanoRemaining);
#endif // _PTHREADS
}

bool Synchronize::isSleeping(void)
{
	bool Value;
#ifdef _PTHREADS
	int ret = pthread_mutex_lock (&mutex);
	CHECK_RET ("pthread_mutex_lock failed, errno %d", errno);
	Value = sleeping;
	ret = pthread_mutex_unlock (&mutex);
	CHECK_RET ("pthread_mutex_unlock failed, errno %d", errno);
#else // _PTHREADS
	Value = sleeping;
#endif // _PTHREADS
	return(Value);
}

LockType Synchronize::getLockType(void)
{
	LockType Value;
#ifdef _PTHREADS
	int ret = pthread_mutex_lock (&mutex);
	CHECK_RET ("pthread_mutex_lock failed, errno %d", errno);
	Value = lockType;
	ret = pthread_mutex_unlock (&mutex);
	CHECK_RET ("pthread_mutex_unlock failed, errno %d", errno);
#else // _PTHREADS
	Value = lockType;
#endif // _PTHREADS
	return(Value);
}

void Synchronize::prepareWaitForLock(LockType type)
{
#ifdef _PTHREADS
	int ret = pthread_mutex_lock (&mutex);
	CHECK_RET ("pthread_mutex_lock failed, errno %d", errno);
	wakeup = 0;
	lockType = type;
	ret = pthread_mutex_unlock (&mutex);
	CHECK_RET ("pthread_mutex_unlock failed, errno %d", errno);
#else // _PTHREADS
	wakeup = 0;
	lockType = type;
#endif // _PTHREADS
}

void Synchronize::wake()
{
#ifdef _WIN32
	SetEvent (event);
#endif // _WIN32

#ifdef _PTHREADS
	int ret = pthread_mutex_lock (&mutex);
	CHECK_RET ("pthread_mutex_lock failed, errno %d", errno);
	wakeup ++;
	ret = pthread_mutex_unlock (&mutex);
	CHECK_RET ("pthread_mutex_unlock failed, errno %d", errno);
	pthread_cond_broadcast (&condition);
#endif // _PTHREADS
}

void Synchronize::shutdown()
{
	shutdownInProgress = true;
	wake();
}

void Synchronize::freeze(void)
{
#ifdef SYNCHRONIZE_FREEZE
	COMPARE_EXCHANGE(&synchronizeFreeze, synchronizeFreeze, 0);
#endif
}

void Synchronize::freezeSystem(void)
{
#ifdef SYNCHRONIZE_FREEZE
	COMPARE_EXCHANGE(&synchronizeFreeze, synchronizeFreeze, true);
	freeze();
#endif
}

} // namespace Nfs

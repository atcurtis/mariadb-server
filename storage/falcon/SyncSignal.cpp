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

#include <errno.h>

#include "Engine.h"
#include "SyncSignal.h"
#include "Thread.h"

#if PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 0

namespace Nfs {

#ifdef _DEBUG
#undef THIS_FILE
static const char THIS_FILE[]=__FILE__;
#endif

static inline void check(int ret, const char *what)
{
	if (ret)
		Error::error("SyncSignal: %s failed, errno %d", what, ret);
}

SyncSignal::SyncSignal(void)
{
	check(pthread_mutex_init(&mutex, NULL), "pthread_mutex_init");
	check(pthread_cond_init(&condition, NULL), "pthread_cond_init");
	lockState = 0;
}

SyncSignal::~SyncSignal(void)
{
	ASSERT(lockState == 0);
	pthread_cond_destroy(&condition);
	pthread_mutex_destroy(&mutex);
}

void SyncSignal::lock(Sync *sync, LockType type, int timeout)
{
	ASSERT(type == Shared || type == Exclusive);
	Thread *thread = Thread::getThread("SyncSignal::lock");
	struct timespec limit;

	if (timeout)
		getTimeLimit(&limit, timeout);

	check(pthread_mutex_lock(&mutex), "pthread_mutex_lock");

	if (lockState < 0 && exclusiveThread == thread)
		++monitorCount;
	else
		{
		int ret = 0;

		while (((type == Shared) ? lockState < 0 : lockState != 0) && ret != ETIMEDOUT)
			{
			ret = (timeout) ? pthread_cond_timedwait(&condition, &mutex, &limit)
							: pthread_cond_wait(&condition, &mutex);

			if (ret != ETIMEDOUT)
				check(ret, "pthread_cond_wait");
			}

		if ((type == Shared) ? lockState < 0 : lockState != 0)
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
}

void SyncSignal::unlock(Sync *sync, LockType type)
{
	check(pthread_mutex_lock(&mutex), "pthread_mutex_lock");

	if (monitorCount)
		--monitorCount;
	else
		{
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

		// Do this with the mutex held. Once we let go of it, somebody may
		// delete this object.

		if (lockState == 0)
			check(pthread_cond_broadcast(&condition), "pthread_cond_broadcast");
		}

	check(pthread_mutex_unlock(&mutex), "pthread_mutex_unlock");
}

int SyncSignal::getState(void)
{
	return lockState;
}

} // namespace Nfs

#endif

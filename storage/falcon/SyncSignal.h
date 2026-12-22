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

#ifndef _SYNC_SIGNAL_H_
#define _SYNC_SIGNAL_H_

#include "SyncObject.h"

namespace Nfs {

/*
	SyncSignal is a SyncObject which can be released by a different thread from
	the one which took it. Falcon uses this to wait for something to finish: it
	is locked exclusively at the start, and unlocked by whoever completes the
	work. A pthread_rwlock_t does not allow that, so this has a mutex and a
	condition variable instead.
*/

#if PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1

// The atomic SyncObject does not mind which thread releases it

typedef SyncObject SyncSignal;

#else

class SyncSignal : public SyncObject
{
public:
	SyncSignal(void);
	virtual ~SyncSignal(void);

	virtual void	lock(Sync *sync, LockType type, int timeout = 0);
	virtual void	unlock(Sync *sync, LockType type);
	virtual int		getState(void);
	using SyncObject::unlock;

private:
	pthread_mutex_t		mutex;
	pthread_cond_t		condition;
	volatile int		lockState;		// -1 exclusive, 0 free, or the number of shared locks
};

#endif

} // namespace Nfs

#endif

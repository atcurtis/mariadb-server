#ifndef _SYNCOBJECT_TRACKED_H_
#define _SYNCOBJECT_TRACKED_H_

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

// SyncObjectTracked.h: interface for the SyncObjectTracked class.
//
//////////////////////////////////////////////////////////////////////
#include "Engine.h"
#if PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1

/*********************************************************************/
/*********************************************************************/

#include "SynchronizationObject.h"
#include "Mutex.h"
#include "SyncObject.h"
#include "atomicfast.h"

namespace Nfs {

#define SYNCOBJECT_TRACKED_MAX_TRACKED 32

class SyncObjectTracked : public SyncObject
{

public:
					SyncObjectTracked();
	virtual			~SyncObjectTracked();
	void			lock(Sync *curSync, LockType lType, int timeOutMiliSeconds=0);
	void			unlock(void);
    void            unlock(Sync *curSync, LockType lType);

private: // maximum protection
	Thread			*TrackedThd[SYNCOBJECT_TRACKED_MAX_TRACKED];
	int				TrackedThreadRptCount[SYNCOBJECT_TRACKED_MAX_TRACKED];
};

} // namespace Nfs

#endif // _SYNCOBJECT_TRACKED_H_
#endif // PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1

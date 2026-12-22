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


#ifndef _SYNC_TEST_H_
#define _SYNC_TEST_H_

#include "Thread.h"
#include "SyncObject.h"
//#define SYNC_TEST_VERIFY_CORRECT 1

namespace Nfs {


class SyncTest : public Thread
{
public:
	SyncTest(void);
	~SyncTest(void);
	
	SyncTest	*myThreads;
	Threads		*myThreadBarn;
	static void testThread(void* parameter);
	void		oneRun(const char *const comment);
	void		test(void);
	void		sharedTestThread(void);
	void		exclusiveTestThread(void);
	JString		format(long number);
	
	bool		st_stop;
	bool		st_ready;
	int			st_count;
#ifdef SYNC_TEST_VERIFY_CORRECT
	int64		st_num;
#endif // SYNC_TEST_VERIFY_CORRECT
	SyncTest	*parent;
	SyncObject	syncObject;
};

} // namespace Nfs

#endif

/////////////////////////////////////////////////////////////////////
// Implementation(s) are in DeferredIndex.{cpp,h}
/////////////////////////////////////////////////////////////////////
// 0: use one alloc for each memory request instead of requesting a large block and controling it in DeferredIndex.cpp
// 1: get 1 large block from memory manager, split it into smaller chuncks in DeferredIndex.cpp ONLY FOR "THIS" DI to satisfy DI memory requests
#define PERFORMANCE_TREE_USE_SPECIALIZED_MEMORY_MANAGER_FOR_DI 0

/////////////////////////////////////////////////////////////////////
// Implementation(s) are in MemMgr*.{cpp,h} , MemoryManager.h
/////////////////////////////////////////////////////////////////////
// 0: standard system malloc/free new/delete
// 1: version 1 of falcon memory manager (large/small blocks)
#define PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION 0

// 0: Do NOT collect statistics
// 1: use non-atomic variables to keep approximate stats
// 2: use atomic variables to keep exact stats
#define PERFORMANCE_TREE_MEMORY_ALLOCATOR_STATS 0

// 0: use pthread locks for SyncObject
// 1: use atomic for SyncObject with Readers having precedence
#ifndef PERFORMANCE_TREE_SYNC_OBJECT_VERSION
#define PERFORMANCE_TREE_SYNC_OBJECT_VERSION 0
#endif

// 0: do NOT keep track of call counts
// 1: DO keep track of call counts  {shared,exclusive,collision,wait,active}
#define PERFORMANCE_TREE_SYNC_OBJECT_STATS 0

// 0: No Debug
// 1: implement history tracking array (SyncObject Names and Caller Names)
// 2: implement history tracking array (above + lock state info)
#define PERFORMANCE_TREE_SYNC_OBJECT_DEBUG 0

// 0: when trying to acquire a contended lock, get on the wait queue immediately
// 1: when trying to acquire a contended lock, spin a few times before getting on the wait queue
// NOTE this requires: PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1
#define PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN 0

// 0: Don't track the spin effectiveness
// 1: Track how effective the spin loop is at acquiring the lock
// NOTE this requires: PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1
// NOTE this requires: PERFORMANCE_TREE_SYNC_OBJECT_USES_SPIN == 1
#define PERFORMANCE_TREE_SYNC_OBJECT_TRACK_SPIN_EFFECTIVENESS 0

// 0: Thread does NOT track locks
// >0: Thread tracks <value> locks via array (32 is a good value)
#define PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS 0

// 0: sleep while priority is above my level
// 1: sleep a small amount when priority is above my level
#define PERFORMANCE_TREE_PRIORITY_VERSION 1

// Some other options.  These are boolean #ifdef options.
//#define PERFORMANCE_TREE_BDB_KNOWS_LOCK_TYPE
//#define PERFORMANCE_TREE_THREAD_IMPLEMENT_LICENSE_WAKEUP
//#define PERFORMANCE_TREE_THREAD_IMPLEMENT_MARKING

// 0: use dual list walk, wake interesting threads until we find the next writer
// 1: use single list walk, wake ALL interesting threads
#define PERFORMANCE_TREE_SERIALLOG_GOPHER_WAKEUP_VERSION 1

// 0: do NOT stall
// 1: DO stall
#define PERFORMANCE_TREE_SERIALLOG_STALL 0

// 0: do NOT Track and print locks held while doing disk IO in the PAGE CACHE
// 1: Track and print locks held while doing disk IO in the PAGE CACHE
// NOTE this requires: PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1
// NOTE this requires: PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0
#define PERFORMANCE_TREE_TRACK_LOCKS_HELD_DURING_PAGE_CACHE_IO 0

// 0: do NOT Track and print locks held while doing disk IO in the SERIAL LOG
// 1: Track and print locks held while doing disk IO in the SERIAL LOG
// NOTE this requires: PERFORMANCE_TREE_SYNC_OBJECT_VERSION == 1
// NOTE this requires: PERFORMANCE_TREE_THREAD_MAX_TRACKED_LOCKS > 0
#define PERFORMANCE_TREE_TRACK_LOCKS_HELD_DURING_SERIAL_LOG_IO 0

//#define TRACE_SYNC_OBJECTS

#if 0
TODO:
- create event notification object based on SyncObject and use it instead of
  Cache.cpp :: syncWait
  Transaction.cpp :: syncIsActive
#endif

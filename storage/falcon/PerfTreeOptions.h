/////////////////////////////////////////////////////////////////////
// Implementation(s) are in DeferredIndex.{cpp,h}
/////////////////////////////////////////////////////////////////////
// 0 == use one alloc for each memory request instead of requesting a large block and controling it in DeferredIndex.cpp
// 1 == get 1 large block from memory manager, split it into smaller chuncks in DeferredIndex.cpp ONLY FOR "THIS" DI to satisfy DI memory requests
#define PERFORMANCE_TREE_USE_SPECIALIZED_MEMORY_MANAGER_FOR_DI 0

/////////////////////////////////////////////////////////////////////
// Implementation(s) are in MemMgr*.{cpp,h} , MemoryManager.h
/////////////////////////////////////////////////////////////////////
// 0 == standard system malloc/free new/delete
// 1 == version 1 of falcon memory manager (large/small blocks)
#define PERFORMANCE_TREE_USE_MEMORY_ALLOCATOR_VERSION 0

// 0 == Do NOT collect statistics
// 1 == use non-atomic variables to keep approximate stats
// 2 == use atomic variables to keep exact stats
#define PERFORMANCE_TREE_MEMORY_ALLOCATOR_STATS 0

// 0: do NOT increment the database age group
// 1: DO increment the database age group
#define PERFORMANCE_TREE_MEM_MGR_CONTROLS_AGE 0

#if 0
INTERNAL_MEM_FOR_DI, ALLOC_VER, ALLOC_STATS, CONTROL_AGE
0, 0, 0, 0 -- 
The servers were restarted 9 times
Spent 262.442 of 352 seconds executing testcases
All 210 tests were successful.

0, 1, 0, 0 -- 
The servers were restarted 9 times
Spent 262.711 of 351 seconds executing testcases
All 210 tests were successful.

1, 1, 0, 0 -- 
The servers were restarted 9 times
Spent 258.175 of 346 seconds executing testcases
All 210 tests were successful.

1, 0, 0, 0 -- 
The servers were restarted 9 times
Spent 267.501 of 356 seconds executing testcases
All 210 tests were successful.
#endif

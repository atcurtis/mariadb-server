# Falcon for MariaDB

Falcon is the transactional storage engine that MySQL AB, and later Sun
Microsystems, developed for MySQL 6.0. MySQL 6.0 was never finished, and Falcon
was dropped along with it. This is Falcon again, running as a loadable plugin
for MariaDB 12.3.

**Do not put data you care about in it.**

## Purpose

This is a historical recreation, done for fun. It has two aims:

- to let people run Falcon on a current server, and read its code with its
  original history;
- to see how Falcon behaves with a garbage collector instead of reference
  counting, and with pthread locks and compiler atomics instead of its own. When
  Falcon was written, C++ had no standard locks or atomics, so an engine had to
  bring them along. Today the platform's can be used.

It is not an attempt to make a production storage engine, or a replacement for
InnoDB. Falcon's design, file format, transaction model and optimistic
concurrency are left as they were. Bugs that crash it or give wrong answers may
get fixed. Limits that belong to the original design are written down in
[KNOWN-LIMITS.md](KNOWN-LIMITS.md) instead.

## Where the code comes from

The history of `storage/falcon` was taken from the MySQL 6.0 source tree and
covers September 2007 to May 2009, so `git log` and `git blame` lead back to
the people who wrote each line. Only the engine's own directory was brought
over, so commit IDs differ from the original tree. The first commit after the
merge ports it to MariaDB; everything described below comes after that.

### Kelly Long's performance tree

Kelly Long worked on Falcon's speed in a separate tree, `mysql-6.0-perf-team-dev`,
from October 2008 to May 2009. That tree was never merged into the main MySQL 6.0
tree. It survives in the
[Software Heritage archive](https://archive.softwareheritage.org/), and its
commits are included here with their original authors, dates and messages. The
last line of each message names the commit in the archive. Twelve commits that
changed nothing in Falcon are left out. The two lines of work are joined in
`06897cbaf78`.

The tree adds, among other things:

- a choice of memory allocator. The default, used here, counts what it hands out
  and gets it from `malloc`;
- a choice of `SyncObject`: the original one, or one built on atomic operations;
- a background thread that clears out old records;
- a page cache that grows as it is needed and has less contention;
- many fixes for memory errors, and for building on Windows and Solaris.

The choices are in `PerfTreeOptions.h`. Here,
`PERFORMANCE_TREE_SYNC_OBJECT_VERSION` 0 is no longer the original `SyncObject`
but the pthread one described below, and it is the default. Set it to 1 for Kelly
Long's.

## What was changed for stability

This work was first done on the main MySQL 6.0 tree and then moved on top of the
performance tree. What it says about crashes and speed was seen on the main tree,
except where noted.

The port worked with one client. With several, it crashed. Most of the crashes
had one cause: memory was freed while another thread was still using it. The
steps below are in the order they were made, with the commit for each.

1. **Change one table at a time** (`410b038764f`). MySQL 6.0 held a global lock
   while creating, dropping and renaming tables, and Falcon relied on it.
   MariaDB locks only the table's name, so Falcon now takes a mutex of its own.

2. **Locks built on pthreads** (`b706e27a603`). `SyncObject`, the
   reader/writer lock used everywhere in Falcon, was made of compare-and-swap
   loops, a private wait queue and a backoff delay. It became a pthread mutex
   and two condition variables, so memory ordering is left to the platform.
   Step 9 changed it again.

3. **A garbage collector, starting with strings** (`e62f33ad319`). `JString`
   counted its users with plain increments. Two threads using a string at once
   could lose a count, and the text was freed too early. Falcon now allocates
   through the [Boehm collector](https://github.com/ivmai/bdwgc), and a string's
   text stays until nothing refers to it.

4. **Index descriptions and collations** (`ab43cfbc580`). One thread could
   delete these while another was reading them. The collector manages them now.

5. **Compiler built-in atomics** (`0e0a0ec4a3d`). The inline assembly for
   compare-and-swap did not tell the compiler about a register it changed. In an
   optimized build, two threads could be given the same transaction object. The
   performance tree's atomics use the built-ins now too. Its x86-64 header was
   adapted from the Linux kernel, and is only in the history.

6. **Connections, databases and configuration** (`942a4151b24`). These had the
   same counting problem as strings. Connections were also leaked, and could
   turn up again in another session. They are now closed when the session ends.

7. **Running the server's own tests** (`152ad5de44e`). This found six more bugs,
   among them a crash when using a prefix index, which came from the port, and
   an auto-increment counter that started again at 1 after its largest value.
   Each has a test in `mysql-test/falcon`.

8. **Attach to the collector once for each statement** (`accdbdd7150`). This one
   is for speed, and gives back much of what step 3 cost concurrent reads. See
   below.

9. **A pthread reader/writer lock** (`6a2d89c06ee`). `SyncObject` is now a `pthread_rwlock_t`,
   plus an owner and a counter so that the owner can lock again. This is for
   speed too: readers no longer take turns. Two locks are released by a different
   thread from the one that took them, which a `pthread_rwlock_t` does not
   allow. They use the mutex version, now called `SyncSignal`.

Falcon also warns now when a statement asks for `LOCK IN SHARE MODE`, which it
has always ignored (`df16852eb5e`).

### Did it help?

These are stress runs of 30 seconds or less, with up to 16 clients:

| Test | Before steps 2 to 9 | After |
|---|---|---|
| Create and drop tables while others use them | crashed in 7 of 11 runs | no crash |
| Reopen tables with constant `FLUSH TABLES` | crashed in 2 of 4 runs | no crash |

Even before these changes, the runs with money
transfers and mixed writes kept their data correct, including after a `kill -9`.

### How the collector is used

`NfsMemMgr` tells the collector about Falcon's memory. Objects of classes
derived from it are reclaimed once nothing refers to them. Most other objects
are still deleted explicitly, but the collector looks in them for references.

- Records and record versions are still reference counted. Their memory comes
  from the performance tree's allocator, not from the collector.
- A server thread is attached to the collector only while it runs a statement
  that uses a Falcon table, or is inside Falcon for something else. The collector
  stops attached threads with a signal, and the server disconnects a client when
  waiting for it is interrupted too often (`net_retry_count`, 10 by default). So
  a thread must not stay attached while its client is idle. A client can also
  stop reading halfway through a result, so Falcon allows more retries while the
  thread is attached.
- The plugin stays in memory once loaded, because the collector keeps addresses
  that point into it.

### What did it cost?

Concurrent writes became faster. Reads first became much slower, mainly because
of the locks (step 2) and the collector (step 3). Steps 8 and 9 won most of that
back.

Thousands of operations per second, with 1 and 8 clients:

| Test | Clients | Before | Step 2: locks | Step 3: collector | Step 8: attach less | Step 9: rwlock (now) | Overall |
|---|---|---|---|---|---|---|---|
| Primary key lookup | 1 | 107 | 104 | 88 | 96 | 98 | -8% |
| | 8 | 478 | 446 | 144 | 349 | 380 | -21% |
| Range of 100 rows | 1 | 20.8 | 18.9 | 13.9 | 18.6 | 19.3 | -7% |
| | 8 | 33.9 | 21.1 | 11.3 | 21.1 | 34.0 | 0% |
| Update | 1 | 20.6 | 20.6 | 20.4 | 20.5 | 20.5 | 0% |
| | 8 | 22.3 | 36.9 | 36.8 | 36.6 | 44.4 | +99% |
| Insert | 1 | 20.6 | 20.5 | 20.7 | 20.8 | 20.5 | 0% |
| | 8 | 16.8 | 24.5 | 23.1 | 23.5 | 26.7 | +59% |
| Mixed transaction | 1 | 9.2 | 8.9 | 7.6 | 7.8 | 8.0 | -13% |
| | 8 | 16.7 | 20.7 | 13.9 | 17.9 | 19.9 | +19% |

"Before" is the port with step 1 already done. Steps 4 to 7 are not shown: none
of them changed a result by more than about 6%, which is within the noise.

- **Locks:** with step 2, concurrent writes gained 46% to 66%, but concurrent
  range reads lost 38%, because readers of the same lock took a mutex in turn.
  The old code used a single compare-and-swap. Step 9 lets readers in together
  again, and helped writes as well.
- **Collector:** most of the loss was not garbage collection itself. Step 3
  attached the thread to the collector at the start of every call into Falcon
  and detached it at the end, which takes a lock that all threads share. A range
  read did that for every row. Step 8 does it once for each statement.

These are rough figures. Each is the median of five 2-second runs on one laptop
(Intel Core i7-1280P), with an optimized build and 200,000 rows that fit in
memory. The order of the builds changed in every round. Most results stayed
within 10% between rounds, but inserts with eight clients varied by up to about
50%, and mixed transactions with eight clients by more than that. Steps 8
and 9 were measured later than the rest, each together with the code just before
it, which gave about the same results as the first time. The workload runs in a stored
procedure, so time spent talking to clients isn't included. Neither is flushing
the log to the drive, which Falcon doesn't do.

### And the performance tree?

It made no measurable difference to this small test. The same operations with
eight clients, in thousands per second:

| Test | Without it | With it, pthread locks (now) | With it, atomic locks | InnoDB |
|---|---|---|---|---|
| Primary key lookup | 371 | 378 | 362 | 547 |
| Range of 100 rows | 34.4 | 34.0 | 34.0 | 181 |
| Update | 42.7 | 43.6 | 42.6 | 208 |
| Insert | 25.3 | 25.4 | 24.7 | 175 |
| Mixed transaction | 19.7 | 20.1 | 19.7 | 70 |

Each figure is the median of three runs, with a 256 MB page cache and 256 MB of
record memory for Falcon. InnoDB ran with a 512 MB buffer pool and
`innodb_flush_log_at_trx_commit=2`.

That says little about the performance tree itself. It was aimed at larger caches
and more clients than this test uses. One gain did show: with only 5 MB of record
memory, four runs without it gave 13 "record memory is exhausted" errors, and
four runs with it gave none.

## What has not been tested

- Long runs, and more data than fits in memory
- Any processor other than x86-64, and any system other than Linux. Data files
  also can't be moved to a machine with a different byte order; see
  [KNOWN-LIMITS.md](KNOWN-LIMITS.md).
- `UNINSTALL PLUGIN`

One failure is unexplained: an early build once destroyed a lock that was still
held (assertion `lockState == 0`). It has not been seen since.

## Building

Falcon needs the Boehm collector's development files (`libgc-dev` on Debian and
Ubuntu). Version 8.2.12 was used here. Without it, CMake leaves Falcon out.

From a build directory outside the source tree:

```bash
cmake /path/to/server -DPLUGIN_FALCON=DYNAMIC
```

```bash
make -j8
```

This produces `storage/falcon/ha_falcon.so`.

## Using it

The plugin is marked experimental, so the server has to be told to accept it.
Copy `ha_falcon.so` to the server's plugin directory and add this to its
configuration:

```ini
[mariadb]
plugin_maturity = experimental
plugin_load_add = ha_falcon
```

Then:

```sql
CREATE TABLE t (id INT PRIMARY KEY, name VARCHAR(50)) ENGINE=Falcon;
```

Falcon detects write conflicts instead of waiting, so an application must be
ready to retry a transaction that fails with error 1020.

## Running the tests

From the build directory:

```bash
mysql-test/mtr --suite=falcon
```

The suite has a short test for each bug fixed during the port, and
`innodb_adapted`: the server's own large InnoDB test, reworked to run on Falcon.
Its expected result records what Falcon does today, including the errors for
features it doesn't have. A pass means that nothing changed, not that Falcon
matches InnoDB.

The server's generic engine tests can be run on Falcon too. Many of those fail
because Falcon lacks a feature or because their expected results are out of
date:

```bash
mysql-test/mtr --suite=storage_engine-falcon --force --max-test-fail=0
```

## License

GNU General Public License, version 2. See [COPYING](../../COPYING).

Nearly every source file has a GPL version 2 notice, with the copyright of MySQL
AB, Sun Microsystems or both. Some also have James A. Starkey's copyright line.
These have no notice of their own. They were part of the MySQL 6.0 source or of
the performance tree, and are left as they were found:

- `CycleLock.cpp`, `CycleLock.h` and `CycleManager.h`
- `PerfTreeOptions.h`, `atomic64.h`, `atomic64-sparc.h`, `atomic64-win32.h` and
  `atomicfast.h`
- `StorageEngineInterface.h`, `StorageParameters.h` and `falcon_probes.h`, which
  is generated by DTrace

Some code comes from elsewhere, as its comments say: the CRC code in
`SerialPipe.cpp` and `Index.cpp` is from zlib, and the SHA-1 code in
`TransformLib/SHATransform.cpp` is Steve Reid's, in the public domain. The Boehm
collector is a separate library with its own permissive license.

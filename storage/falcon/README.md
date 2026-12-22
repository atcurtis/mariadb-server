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
- to see how Falcon behaves with a different approach to its two most delicate
  parts: a garbage collector instead of reference counting, and the platform's
  own locks and atomics instead of hand-written ones.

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

## What was done to make it crash less

The port worked with one client. With several, it crashed. Most of the crashes
had one cause: memory was freed while another thread was still using it. The
steps below are in the order they were made, with the commit for each.

1. **Change one table at a time** (`410b038764f`). MySQL 6.0 held a global lock
   while creating, dropping and renaming tables, and Falcon relied on it.
   MariaDB locks only the table's name, so Falcon now takes a mutex of its own.

2. **Locks built on pthreads** (`b706e27a603`). `SyncObject`, the
   reader/writer lock used everywhere in Falcon, was made of compare-and-swap
   loops, a private wait queue and a backoff delay. It is now a pthread mutex
   and two condition variables, so memory ordering is left to the platform.

3. **A garbage collector, starting with strings** (`e62f33ad319`). `JString`
   counted its users with plain increments. Two threads using a string at once
   could lose a count, and the text was freed too early. Falcon now allocates
   through the [Boehm collector](https://github.com/ivmai/bdwgc), and a string's
   text stays until nothing refers to it.

4. **Index descriptions and collations** (`ab43cfbc580`). One thread could
   delete these while another was reading them. The collector manages them now.

5. **Compiler built-in atomics** (`0e0a0ec4a3d`). The inline assembly for
   compare-and-swap did not tell the compiler about a register it changed. In an
   optimized build, two threads could be given the same transaction object.

6. **Connections, databases and configuration** (`942a4151b24`). These had the
   same counting problem as strings. Connections were also leaked, and could
   turn up again in another session. They are now closed when the session ends.

7. **Running the server's own tests** (`152ad5de44e`). This found six more bugs,
   among them a crash when using a prefix index, which came from the port, and
   an auto-increment counter that started again at 1 after its largest value.
   Each has a test in `mysql-test/falcon`.

Falcon also warns now when a statement asks for `LOCK IN SHARE MODE`, which it
has always ignored (`df16852eb5e`).

### Did it help?

These are stress runs of 30 seconds or less, with up to 16 clients:

| Test | Before steps 2 to 7 | After |
|---|---|---|
| Create and drop tables while others use them | crashed in 7 of 11 runs | no crash |
| Reopen tables with constant `FLUSH TABLES` | crashed in 2 of 4 runs | no crash |

Not everything was broken. Even before these changes, the runs with money
transfers and mixed writes kept their data correct, including after a `kill -9`.

### How the collector is used

`NfsMemMgr` tells the collector about Falcon's memory. Objects of classes
derived from it are reclaimed once nothing refers to them. Most other objects
are still deleted explicitly, but the collector looks in them for references.

- Records and record versions are still reference counted, in pools of their own.
- A server thread is attached to the collector only while it is inside Falcon.
- The plugin stays in memory once loaded, because the collector keeps addresses
  that point into it.

### What did it cost?

Reads became slower, and concurrent writes became faster. Two steps account for
nearly all of it: the locks (step 2) and the collector (step 3).

Thousands of operations per second, with 1 and 8 clients:

| Test | Clients | Before | Locks (step 2) | Collector (step 3) | Now | Overall |
|---|---|---|---|---|---|---|
| Primary key lookup | 1 | 107 | 104 | 88 | 87 | -19% |
| | 8 | 478 | 446 | 144 | 146 | -70% |
| Range of 100 rows | 1 | 20.8 | 18.9 | 13.9 | 13.8 | -34% |
| | 8 | 33.9 | 21.1 | 11.3 | 11.3 | -67% |
| Update | 1 | 20.6 | 20.6 | 20.4 | 20.1 | -3% |
| | 8 | 22.3 | 36.9 | 36.8 | 36.5 | +63% |
| Insert | 1 | 20.6 | 20.5 | 20.7 | 20.6 | 0% |
| | 8 | 16.8 | 24.5 | 23.1 | 22.8 | +36% |
| Mixed transaction | 1 | 9.2 | 8.9 | 7.6 | 7.8 | -16% |
| | 8 | 16.7 | 20.7 | 13.9 | 14.5 | -13% |

"Before" is the port with step 1 already done. Steps 4 to 7 are not shown: with
one client or eight, none of them changed a result by more than about 6%, which
is within the noise.

- **Locks:** concurrent writes gained 46% to 66%. Concurrent range reads lost
  38%, because readers of the same lock now take a mutex in turn, where the old
  code used a single compare-and-swap.
- **Collector:** most of the loss is not garbage collection itself. A server
  thread is attached to the collector at the start of every call into Falcon and
  detached at the end, so that the collector's signals can't interrupt the
  server's own waits. In an experiment which left threads attached, lookups with
  eight clients went from 146,000 back to about 430,000 per second, and range
  reads from 11,300 to about 21,600. That is not in this code: the server
  disconnects a client after too many interrupted waits.

These are rough figures. Each is the median of five 2-second runs on one laptop
(Intel Core i7-1280P), with an optimized build and 200,000 rows that fit in
memory. The order of the builds changed in every round. Most results stayed
within 10% between rounds, but some with eight clients varied by up to about
50%, mainly inserts and mixed transactions. The workload runs in a stored
procedure, so time spent talking to clients isn't included. Neither is flushing
the log to the drive, which Falcon doesn't do.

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

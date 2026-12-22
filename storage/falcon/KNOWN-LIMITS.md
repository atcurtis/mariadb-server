# Falcon on MariaDB: known limits

This port recreates a historical storage engine. It is not meant for
production, and the limits below are recorded, not planned work.

## Only lightly tested, and only on x86-64

Everything has been run on one kind of machine: 64-bit x86 with Linux. Even
there the testing was limited to short runs, small tables that fit in memory,
and no more than 16 clients.

Your mileage will vary on other platforms. The original Falcon was built on
others, PowerPC and SPARC among them, and the code for that is mostly still
here. This port has never been compiled or run on any of them. Three things to
watch for:

- **Memory ordering.** x86 is forgiving about the order in which threads see
  each other's writes. ARM and POWER are not. The locks and atomics now come
  from the platform and the compiler, which should help, but some of Falcon's
  shared data is read without a lock, and x86 can hide problems there.
- **Reader/writer locks.** A Falcon thread sometimes takes a shared lock which it
  already holds. That is safe with glibc, where a waiting writer does not hold up
  new readers. On a platform where writers go first, it can deadlock.
- **Byte order.** See the next section.

## Data files depend on the machine's byte order

Falcon's files can't be moved between little-endian machines (x86, and ARM and
POWER as Linux normally runs them) and big-endian ones (older PowerPC, SPARC,
s390x). To move data, dump it as SQL and load it again. Copying files between
machines with the same byte order has not been tested either.

### What is stored how

Page and log block headers are C structures written to disk as they are in
memory, so their numbers are in the machine's own byte order. Most of what is
inside them is encoded byte by byte and is the same everywhere.

| Data | Where | Byte order |
|---|---|---|
| Page type, checksum and page number | `Page.h` | machine's own |
| File header: version, page size, creation time and so on | `Hdr.h` | machine's own |
| Fixed fields of data, index, section, record locator, inventory, sequence, overflow and inversion pages | `DataPage.h`, `IndexPage.h`, `SectionPage.h` and the like | machine's own |
| Log block header: block numbers, length, creation time, version | `SerialLogBlock` in `SerialLog.h` | machine's own |
| Numbers in log records | `SerialLogRecord::putInt()` | same everywhere |
| Section pages copied whole into the log | `SRLSectionPromotion.cpp` | machine's own |
| Column values in records | `EncodedDataStream.cpp` | same everywhere |
| Index keys and record numbers in indexes | `IndexKey.cpp`, `IndexNode.h` | same everywhere |
| Record numbers in the oldest index format, which new indexes don't use | `Index2Node.h` | machine's own |

The serial log has the same problem as the tablespaces, so recovery can't be
done on a machine with the other byte order.

### What happens if you try

Nothing in the files records their byte order, and there is no check for it.
The version check catches it by accident: version 2 read the wrong way round is
512, which is newer than Falcon supports. This was tried on x86-64 by swapping the
numbers in the header of a `falcon_master.fts` file. The plugin failed to load,
Falcon's files were left unchanged, and the server's log said:

```
Falcon: create database failed : can't create file ".../falcon_master.fts", File exists (17)
prior open database failure was: Falcon on disk structure version 512.1024 is not supported by version 2.4 server
```

As the first line shows, Falcon tries to create a new database when it can't
open the old one. Only the existing file stops it, so keep a copy.

The page checksum doesn't help here. It is skipped when the page size looks
larger than what was read, which is the case with a swapped header.

### Running on a big-endian machine

This should work as long as the files stay on such machines, but it is
untested. The code that turns numbers into index keys and stored values picks
its byte order with `#ifdef _BIG_ENDIAN`, in these files:

- `IndexKey.cpp`: numeric index keys
- `EncodedDataStream.cpp`: floating point values in records
- `StorageDatabase.cpp`: `FLOAT` and `DOUBLE` keys received from the server
- `RepositoryVolume.cpp`: blob repository keys
- `Btn.cpp`: debug output only

Neither Falcon nor MariaDB's build defines `_BIG_ENDIAN`. It has to come from
the compiler or the system's headers, and not every big-endian platform
provides it. Without it, Falcon would use the little-endian code there. Numeric
index keys would then sort wrongly, so range searches and `ORDER BY` could give
wrong answers without any error. Check this first on such a machine. MariaDB's own
`WORDS_BIGENDIAN` is set by its build and would be a safer test.

`DATETIME`, `TIMESTAMP` and `TIME` columns in MariaDB's current format are read
and written one byte at a time, so they don't depend on the byte order.

## Commits are not flushed to the drive

Falcon writes its serial log at commit but, on Linux, never asks the drive to
flush it. A power cut can therefore lose transactions that were reported as
committed. A crash or kill of the server alone does not.

- `IO::setWriteFlags()` turns on `O_DIRECT` with `fcntl(F_SETFL)`. That skips
  the operating system's cache, not the drive's own.
- With `falcon_direct_io=0` it asks for `O_SYNC` instead. Linux accepts that
  call but ignores the flag, so the log is not flushed then either, and it also
  stays in the operating system's cache for a while.
- `fsync()` is only called when setting both flags fails, which doesn't happen
  on Linux.

This is how Falcon originally behaved, not something the port introduced.

InnoDB's nearest setting is `innodb_flush_log_at_trx_commit=2`, but that still
flushes about once a second. Falcon has no such timer for its log, so there is
no fixed limit on what can be lost. Compare speed against that setting, not
against `1`.

Falcon does write commits from several clients together. With a flush forced
after each log write, a quick test on one laptop gave about 1,500 updates per
second with one client and 7,000 with eight. A setting like InnoDB's could be
added in `SerialLogFile::write()` and the serial log's writer.

## Locking and isolation

- `LOCK IN SHARE MODE` does not lock rows. Falcon gives a warning.
- `SERIALIZABLE` and `READ UNCOMMITTED` are not supported. Falcon gives a
  warning.
- Falcon can report a write conflict (error 1020) where InnoDB would wait.
  The application should retry the transaction.

## Memory settings

`falcon_page_cache_size` is 128 MB by default and `falcon_record_memory_max`
250 MB. MySQL 6.0 used 4 MB and 250 MB. The performance tree raised them to 2 GB
and 1 GB, which is too much for a machine that Falcon is only being tried on.
Raise them for larger tables.

With very little record memory (5 MB), a test that moves money between accounts
sometimes ended with a wrong total. This was seen before the performance tree was
merged. It did not happen in later runs with or without that tree, and the cause
was not found. Don't set `falcon_record_memory_max` that low.

## Not supported

- Foreign keys
- Indexes on `TEXT` and `BLOB` columns, and descending indexes
- Virtual columns
- `HANDLER`, `ANALYZE TABLE` and `REPAIR TABLE`
- XA transactions
- A double quote in the name of a secondary index
- Temporary tables with a secondary index or an `AUTO_INCREMENT` column, when the
  last part of the server's `tmpdir` has a dot in it, such as `/data/tmp.1`.
  Falcon uses that part as a schema name and doesn't quote it. The error
  wrongly says that the table already exists, or "Wrong index given to a
  function".

## Speed

In a quick comparison with InnoDB (200,000 rows, all in memory), Falcon was 1.2
to 4 times slower with one client and 1.4 to 7 times slower with eight.

Part of the gap for primary key lookups comes from the changes made here to stop
the crashes, not from the original Falcon. The [README](README.md) has measurements
for each step.

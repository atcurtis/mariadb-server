# Code after AS: inline bodies for external language routines

An external language routine can carry its code in the statement, after
`AS`, instead of naming code elsewhere with `EXTERNAL NAME`. This is the
syntax MySQL uses for JavaScript stored programs, and WL820 has a
JavaScript language with it (see [JavaScript](#javascript) below, and
`WL820.md`).

```sql
CREATE FUNCTION add1(n INT) RETURNS INT NO SQL LANGUAGE Perl
AS $$ my ($n) = @_; return $n + 1; $$;

CREATE PROCEDURE rows_p(n INT) NO SQL DYNAMIC RESULT SETS 1 LANGUAGE Perl
AS $perl$
  return [map { [$_, "row $_"] } 1 .. $_[0]];
$perl$;
```

## Syntax

```
CREATE {FUNCTION | PROCEDURE} name (...) [RETURNS ...]
  [characteristic ...] LANGUAGE lang [characteristic ...]
  AS {dollar-quoted text | 'string'}
```

- `AS` takes the place of `EXTERNAL NAME '...'`, after the characteristics.
  `LANGUAGE` must name an external language, not `SQL`.
- The code is between two dollar quotes, `$tag$ ... $tag$`. The tag is
  empty (`$$`) or a letter or `_` and then letters, digits and `_`. Case
  matters: `$JS$ ... $js$` does not close.
- The code ends at the first copy of the opening quote. Nothing in it is an
  escape, so `'`, `\` and `;` mean nothing special; pick a tag that is not
  in the code, as `$perl$` above, to have `$$` in it.
- A quoted string works too, `AS 'code'`, with the usual escapes.
- A dollar quote is read as one only where code can follow: after `AS` in a
  routine with an external `LANGUAGE`. Elsewhere `$$` and `$a$` are still
  names, as before (`SELECT 1 AS $$`).
- The statement is stored as written, quotes included, so `SHOW CREATE`,
  `mysql.proc.body`, `INFORMATION_SCHEMA.ROUTINES.ROUTINE_DEFINITION`,
  mysqldump and the binary log all show `AS $$...$$`.
  `ROUTINES.EXTERNAL_NAME` is NULL for such a routine.

## Languages

| Language | Code after AS |
|----------|---------------|
| Perl | yes: the body of an anonymous sub, with the arguments in `@_` |
| JavaScript | yes: the body of an async function, with the parameters as its variables |
| Deep_Thought (example) | yes: returns the code, its arguments by name and its type, for the tests |
| Java | no: it has no compiler inside |
| Wasm | yes: a component in WebAssembly's text format with one function, see `WL820-Wasm.md` |
| XML-RPC | no |

A language without it refuses the routine at `CREATE` with
`LANGUAGE <name> does not support AS`.

The code is compiled at `CREATE`, so an error in it fails the statement with
the language's message, and again at the first call in each statement.

## The clients

The `mariadb` client and mysqltest read a dollar quote by the same rule as
the server, so a `;` in the code does not end the statement and no
`DELIMITER` is needed. The client shows the prompt `$> ` while a dollar
quote is open. A delimiter that begins with `$` is still a delimiter.

## Blocks

Code in an external language can also run without a routine, as a block:

```sql
BEGIN NOT ATOMIC LANGUAGE Perl (n INT = 41, t TEXT = 'v')
AS $$ my ($n, $t) = @_; return [[ "$t " . ($n + 1) ]]; $$ END;
```

- The form is `BEGIN NOT ATOMIC LANGUAGE lang [([name type = value, ...])]
  AS code END`, with the code as after `AS` in `CREATE`; `()` is the same as
  no list. It is a statement by
  itself, like an SQL `BEGIN NOT ATOMIC` block: from a client, in `PREPARE`
  or `EXECUTE IMMEDIATE`, not inside a routine, and not in Oracle mode.
- It runs as a procedure would: it can return result sets and run SQL. Each
  parameter is `IN`, with a name and an SQL type as a procedure's, and a
  value: `?` in a prepared statement, or any expression. The values are
  converted to the declared types and are the arguments, as for a `CALL`:
  Perl gets them in `@_`, and `compile()` gets the names and types.
- It needs what `CREATE` of an external routine needs: `SUPER`, and a
  language with code after `AS`.
- A prepared block is compiled once, at `PREPARE`, so an error in the code
  fails the `PREPARE`, and each `EXECUTE` runs it with the values bound
  then. The compiled code goes with the statement: at `DEALLOCATE PREPARE`,
  when the statement is prepared again, or when the session ends. A block
  sent directly is compiled once and goes at the end of its statement.
- This is meant for server prepared statements over the binary protocol,
  as `mysql_stmt_prepare()` and `mysql_stmt_bind_param()` make them, or
  Connector/J with server prepares:

```c
stmt= mysql_stmt_init(mysql);
mysql_stmt_prepare(stmt, "BEGIN NOT ATOMIC LANGUAGE Perl (n INT = ?, t TEXT = ?)"
                         " AS $$ my ($n, $t) = @_; return [[ \"$t $n\" ]]; $$ END", -1);
/* bind n and t with mysql_stmt_bind_param(), then execute as often as needed */
```

- The block itself is not written to the binary log; SQL it runs is, by
  statement, as for a `CALL`.
- In a parameter's type, `COMPRESSED` takes no `=`: after `COMPRESSED` an
  `=` is its compression method's, as everywhere else.

## JavaScript

The plugin `psm_quickjs` (shown as `QuickJS` in `INFORMATION_SCHEMA.PLUGINS`)
gives the language `JavaScript`, run by Fabrice Bellard's QuickJS engine. It
implements the JavaScript API that MySQL documents for its JavaScript stored
programs, written from the public manual only, with the names under
`mariadb`.

```sql
CREATE FUNCTION gcd(a INT, b INT) RETURNS INT NO SQL LANGUAGE JavaScript AS $$
  while (b !== 0)
    [a, b] = [b, a % b];
  return Math.abs(a);
$$;

CREATE PROCEDURE names_of(OUT r TEXT) READS SQL DATA LANGUAGE JavaScript AS $$
  const res = session.runSql('SELECT name FROM t WHERE id > ?', [10]);
  r = res.fetchAll().map(row => row.name).join(',');
$$;
```

### The code

- The code is the body of an async function in strict mode. The
  parameters are its variables: an `OUT` or `INOUT` parameter is set by
  assigning it, and a function returns its result. `await` works, and
  promises the code leaves running are run to their end before the call
  returns.
- A promise (or any thenable) that the code returns, or sets into an `OUT`
  or `INOUT` parameter, is resolved before it is stored: its value is
  stored, its rejection is thrown, and one that never settles fails the
  call with "the code waits for a promise which is never settled".
- A parameter's name must be a JavaScript name, and not `mariadb`,
  `mysql` or `console`, which are the API's.
- The code is compiled at `CREATE`: a syntax error fails it with
  `ER_ERROR_WHEN_EXECUTING_COMMAND` and "JavaScript: SyntaxError: ...",
  with the line in the code.
- A procedure, function, trigger's function or block can run SQL unless it
  is `NO SQL`; in a function or trigger the server refuses what it refuses
  to SQL there, such as `COMMIT` or SQL on tables.

### Globals

- Each compiled routine has a JavaScript context of its own, which lasts
  as long as the server keeps the routine: from its first call in a
  client statement to the end of that statement. So `globalThis` is shared
  by the rows of one statement and by the calls inside one `CALL`, not
  kept from one statement to the next.
- A prepared block keeps its context from `PREPARE` to `DEALLOCATE
  PREPARE`, so globals carry from one `EXECUTE` to the next.
- A routine that reaches itself again through SQL runs in the context of
  its outer call, sharing its globals.
- The promises of a session wait in one queue. A JavaScript routine reached
  through SQL while its caller has promises waiting fails with "a routine
  called while its caller has promises waiting to run", so that it never
  runs the caller's promises with its own connection and rights. Call SQL
  that reaches JavaScript after the caller's promises have run, as after an
  `await`.
- There is no `FinalizationRegistry`: its callbacks would run in whichever
  routine of the session collects the garbage.
- MySQL says that `globalThis` lasts only for one call. A new context for
  each call would make a function over many rows pay to set up a context
  for each row, so this follows the Perl language instead.

### Values

| SQL | JavaScript |
|-----|------------|
| integers | `Number` when exact; otherwise by `integerType` |
| `DECIMAL` | `String`, or `Number` with `decimalType` |
| `FLOAT`, `DOUBLE` | `Number` |
| `DATE`, `DATETIME`, `TIMESTAMP` | `Date`, the instant in the session's time zone |
| `TIME` | `String` |
| `YEAR` | `Number` |
| `BIT` | `Number`, or `BigInt` when it is not exact |
| text, `ENUM` | `String` |
| `SET` | `Set` of its members |
| binary strings, `BLOB` | `Uint8Array` |
| `JSON` | the parsed value |
| `VECTOR` | `Uint8Array` of its bytes |
| `NULL` | `null` |

Numbers do not go through text where the protocol gives them as numbers:
routine arguments and results, the values bound to a prepared statement
(a `BigInt` as its 64 bits), and the integers and floating point numbers of
a prepared statement's rows. The rows of a text query come as text, as the
text protocol sends them, so a `FLOAT` there is the number its text gives,
while from a prepared statement it is the float's own value as a double.

Back to SQL, `null` and `undefined` are `NULL`; a `Date` is stored in the
session's time zone, a `Set` as its members, bytes as a `Uint8Array`,
another typed array or an `ArrayBuffer`, and a value for `JSON` by
`JSON.stringify()` (a `Date` or a `BigInt` in it is an error). A value that
can not be converted is an error naming the parameter or the result.

### SQL from JavaScript

- `session.sql(q).execute()` and `session.runSql(q, [values])` run a
  statement and return a `SqlResult`: `fetchOne()`, `fetchAll()`,
  `nextResult()`, `getColumns()`, `getColumnNames()`,
  `getAffectedItemsCount()`, `getAutoIncrementValue()`, `getWarnings()` and
  `getExecutionTime()`. A row is read as `row.name`, `row['name']` or
  `row[2]`.
- `session.prepare(q)` prepares a statement on the server; `bind()` keeps
  its values, so a later `bind()` can give fewer; then `execute()` and
  `deallocate()`.
- Options, for one statement or through `session.setOptions()` for the rest
  of the call: `integerType` (`mariadb.IntegerType`: `BIGINT`, `STRING`,
  `UNSAFE_BIGINT`, `UNSAFE_STRING`), `decimalType` (`mariadb.DecimalType`),
  `charsetName` (the character set the statement is sent in; results are
  always in utf8mb4) and `passResultToClient` (the statement's result sets
  go to the caller, for a procedure with `DYNAMIC RESULT SETS`).
- `session.x` reads the session variable `@x`, and `session.x = v` sets it.
- Schemas and tables: `getDefaultSchema()`, `getSchema()`, `getSchemas()`,
  `createSchema()`, `dropSchema()`; a schema's `getTable()`, `getTables()`,
  `getFunction()` and `getProcedure()`. A routine is called as a
  JavaScript function; an `OUT` or `INOUT` argument is a `mariadb.arg()`,
  whose `val` holds what came out.
- Transactions: `startTransaction()`, `commit()`, `rollback()`,
  `setSavepoint()`, `releaseSavepoint()`, `rollbackTo()`, `autocommit()`.
- `mariadb.rand()`, `mariadb.sleep()`, `mariadb.uuid()` and
  `mariadb.isUUID()`.

### Errors

- A statement that fails throws a `SqlError` with `message`, `code` (the
  error number) and `sqlState`. Not caught, the caller gets the original
  error.
- `throw new SqlError(sqlState, message, number)` acts as `SIGNAL`: the
  caller gets that SQLSTATE, message and number (1644 when none is given).
  `SqlError` and `mariadb.SQLError` are the same class.
- Any other error that is not caught fails the call with
  `ER_ERROR_WHEN_EXECUTING_COMMAND` and "JavaScript: <name>: <message>",
  and its stack goes to the error log.
- `KILL` and `max_statement_time` stop running JavaScript with their usual
  errors.

### The console

`console.log()`, `info()` and `debug()` write a note into the server's
error log, `warn()` a warning and `error()` an error, each prefixed with
"JavaScript:", the connection id and the routine's name. `clear()` does
nothing. A `console.log()` in a function over many rows writes a line for
each row.

### System variables

- `quickjs_memory_limit`: the most memory, in bytes, the JavaScript of a
  session may use together; 64M by default, 0 for no limit.
- `quickjs_stack_size`: the most stack, in bytes, JavaScript may use; 1M by
  default, and never more than the server's thread stack leaves.

### Libraries

A JavaScript library is a module: its code after `AS`, or a module file
by `EXTERNAL NAME`, in `psm_library_dir`, with the files it imports.

```sql
CREATE LIBRARY strings LANGUAGE JavaScript AS $$
  export function shout(s) { return s.toUpperCase() + '!'; }
$$;
CREATE LIBRARY geo LANGUAGE JavaScript EXTERNAL NAME 'js/geo/main.js';

CREATE FUNCTION greet(who TEXT) RETURNS TEXT NO SQL LANGUAGE JavaScript
  USING (strings, geo AS g)
AS $$ return strings.shout('hello ' + who) + ' ' + g.where(); $$;
```

- **A routine** gets each library of its `USING` as a constant named by
  its alias, or else by the library's name, whose value is the module's
  namespace: its exports. The name must be a JavaScript name, not
  `mariadb`, `mysql` or `console`, and not that of a parameter or of
  another library of the list; `CREATE` names a name which isn't.
  `await import('db.name')` in a routine's code loads a library which
  `USING` doesn't name, by its database and name.
- **Imports in a library.** A bare specifier, `import { x } from 'other'`,
  is the library `other` of the importing library's database, and
  `db.other` one of another database; libraries can import each other.
  `./` and `../` import a file relative to the importing file, and only
  from the directory of the library's file, where symbolic links lead: a
  library after `AS` has no files to import, and `../outside.js` leaving
  the directory fails the load and names the specifier. A file imported
  from two places is one module, and so is the library's own file
  imported by a path. Anything else, as a URL or `a/b`, can not be
  imported. `import.meta.url` is the module's name: `library:db/name` for
  a library, `library:db/name/path` for one of its files.
- **Loading.** `CREATE` and `OPTIMIZE LIBRARY` compile the module and the
  files it imports, without running any of it: a syntax error or a
  missing file fails them with "JavaScript: ...", and a library it
  imports by name need not exist yet. What is loaded is a copy, so the
  files in `psm_library_dir` may change without changing the library
  until it is loaded again; a load which fails leaves the copy before it,
  and one which finds the same files keeps it. The copy holds the files
  the library imports with `import` declarations, so `import()` of a file
  at run time finds only those.
- **The cache.** Under `<psm_cache_dir>/quickjs`, `libs/<db>.<name>` is a
  symbolic link to the library's copy, `cache/<db>.<name>.<date>-<time>.
  <nanoseconds>`, with its files under `files/`, the name of its
  module in `main` and the version of its definition in `version`. A load makes a new copy and renames a new link over
  the old one. Names with characters other than letters, digits and `_`
  are written with `@` and four hex digits for each UTF-16 unit, as the
  Java plugin does.
- **When a copy goes.** A process using a copy, while a routine compiles
  or an `import()` runs, has a file `lock.<pid>` in it. A copy which its
  link no longer names gets a file `zombie.<pid>`, and is removed when no
  live process has a lock on it: by the load which replaced it, by the
  last user to let it go, or when the plugin stops. Locks of processes
  which are gone are cleared, and copies no link names are removed, by
  `OPTIMIZE LIBRARY` and when the server starts; a crash may leave a few
  until then. `DROP LIBRARY` removes the link, and the copy goes so.
- **Running.** A library's code runs in the routine's context, once in
  each statement, when the routine is first called; one whose code
  throws fails the call with that error. A routine compiled after
  `OPTIMIZE LIBRARY` gets the new code: routines are compiled for each
  statement, as `globalThis` lasts for the statement. A library dropped
  since fails the call with "LIBRARY db.name does not exist".
- **Fenced**, the fence process reads the same directory, so libraries
  loaded in the server or in a fence are the same, unless
  `psm_fenced_cache_dir` or `psm_fence_socket` gives it another. A library without
  a link, as after the cache was emptied, or whose copy is of another
  version than its definition, is loaded again from the definition when a
  routine using it is compiled. An `import()` in a routine's code can't
  ask the server while it runs, so it takes the copy there is. With two
  directories there is none after the library changed, in the one where it
  wasn't loaded, until a routine there has it in `USING`: `import()` is then
  an error, and `OPTIMIZE LIBRARY` doesn't help. Name the library in `USING`.
- **Privileges.** The routine needs `EXECUTE` on the libraries of its
  `USING` and on those they import.

### Where it differs from MySQL

- The API is under `mariadb`; `mysql` is the same object, for code written
  for MySQL.
- On `Schema` and `Table`, the manual's second `getName()` (the name of
  the schema) is `getSchema()`.
- `integerType` is `UNSAFE_STRING` by default: a `Number` when exact,
  otherwise a `String`.
- `SqlError` has `code` and `sqlState`; the manual shows only `name` and
  `message`.
- `globalThis` lasts for the statement, as above.
- The console writes into the error log. There are no `mle_*` functions:
  a debugger working with a client is planned instead.
- `mariadb.isUUID()` is done in JavaScript, as MariaDB has no `IS_UUID()`;
  it gives 1, 0, or `null` for `null`.
- `VECTOR` is a `Uint8Array` of its bytes; the manual's `Float32Array`
  waits for the type handling of `VECTOR`.

Of the kinds of example in MySQL's manual for JavaScript stored programs,
all run (see `psm.js_examples`) but the one with `VECTOR` arguments as
`Float32Array`, and those reading the console back with `mle_*` functions,
which run with their lines in the error log. Their SQL needs MariaDB's
form: `VALUES (...)` for `VALUES ROW(...)`, `SELECT * FROM t` for `TABLE t`,
`VEC_FromText()` for `STRING_TO_VECTOR()`; `VECTOR_DISTANCE()` is not in
MariaDB.

### Where it is built

QuickJS comes from the distribution's `libquickjs` package, 2025.04.26 or
later, linked into the plugin. Where that is missing or older, the plugin
is not built: in Debian 12, Ubuntu 24.04, and anything but Unix.

## For plugin writers

A language supports code after `AS` by giving the member `compile` of its
`st_mysql_psm` descriptor, in `include/mysql/plugin_psm.h`:

```c
int (*compile)(MYSQL_THD thd, MYSQL_PSM_ROUTINE *handle,
               const char *body, size_t body_length,
               const struct st_mysql_psm_param *params, int param_count);
```

- `NULL` means the language does not support code after `AS`.
- `body` is the code without its quotes, in utf8mb4, whatever the
  character set of the connection that created the routine.
- `params` describes each parameter: its name, its mode (`IN`, `OUT`,
  `INOUT`), and its type as `SHOW CREATE` writes it. For a function the
  last entry is the result, with mode `RETURN`; for a table function its
  type is `TABLE`. `find()` gets the same list for `EXTERNAL NAME`. When
  the routine runs, parameter `i` is index `i` as in `compile()`, and the
  result is index -1.
- On success, set `*handle` and return 0; the server releases it with
  `release()`, as it does a handle from `find()`. On failure, report the
  error and return non-zero.
- The server calls `compile()` at `CREATE`, and at the first call of the
  routine in a statement, where it calls `find()` for `EXTERNAL NAME`.

## Not done yet

- A library from `package.json`, which belongs with a language for
  Node.js and its packages rather than with plain JavaScript.
- A prepared `CALL` of a routine with code after `AS` still compiles it at
  each `EXECUTE`; only a block keeps its code compiled.

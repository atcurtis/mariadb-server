# Code after AS: inline bodies for external language routines

An external language routine can carry its code in the statement, after
`AS`, instead of naming code elsewhere with `EXTERNAL NAME`. This is the
syntax MySQL uses for JavaScript stored programs, and the first step toward
a JavaScript language for WL820 (see `WL820.md`).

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
| Deep_Thought (example) | yes: returns the code, its arguments by name and its type, for the tests |
| Java | no: it has no compiler inside |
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

## For plugin writers

A language supports code after `AS` by giving the last member of its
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
  type is `TABLE`. Names are given only here: when the routine runs,
  parameter `i` is index `i` as in `compile()`, and the result is index -1.
- On success, set `*handle` and return 0; the server releases it with
  `release()`, as it does a handle from `find()`. On failure, report the
  error and return non-zero.
- The server calls `compile()` at `CREATE`, and at the first call of the
  routine in a statement, where it calls `find()` for `EXTERNAL NAME`.

## Not done yet

- A JavaScript language. It is meant to implement the JavaScript SQL API
  that MySQL documents for its JavaScript stored programs, written from the
  public manual only.
- `USING` a library of shared code.
- A prepared `CALL` of a routine with code after `AS` still compiles it at
  each `EXECUTE`; only a block keeps its code compiled.

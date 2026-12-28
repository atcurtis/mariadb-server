# WebAssembly routines

`LANGUAGE Wasm` runs a function of a WebAssembly component as a stored
routine: code in Rust, C or any other language which compiles to one, which
becomes machine code when its library is created. [Wasmtime](https://wasmtime.dev) runs it, always in a
fence process and never in the server, so it is in two boxes: a component
reaches nothing but its own memory and what it is given, and if Wasmtime
itself failed, that would end one process and not the server.

```sql
CREATE LIBRARY text_tools LANGUAGE Wasm EXTERNAL NAME 'text_tools.wasm';

CREATE FUNCTION slug(title TEXT) RETURNS TEXT DETERMINISTIC NO SQL
  LANGUAGE Wasm USING (text_tools) EXTERNAL NAME 'slug';

SELECT slug('Hello, World!');
```

See `WL820.md` for libraries, fenced routines and the other languages.

## What it needs

- **The server started with `--psm-fence`.** Without it a call is an error.
- **Wasmtime's C library, version 48 or later, when the server is built.**
  No distribution packages it, so the packages of the fork don't have this
  plugin. Wasmtime's
  [releases](https://github.com/bytecodealliance/wasmtime/releases) have it
  as `wasmtime-v<version>-<platform>-c-api.tar.xz`; unpack it anywhere, and

  ```
  cmake ... -DCMAKE_PREFIX_PATH=/path/to/wasmtime-v48.0.12-x86_64-linux-c-api
  ```

  The build never downloads it. Without it the plugin is not built, and
  `cmake` says why; with `-DPLUGIN_PSM_WASM=YES` that is an error. The
  library must have its compiler, components, WASI and the text format, as
  the release's `lib/libwasmtime.a` has. It becomes part of `psm_wasm.so`,
  so the server's machine needs nothing else. Tested with 48.0.12, a
  long-term support release, and 52.0.1.
- `INSTALL SONAME 'psm_wasm'`.

## Writing a component

A component says in [WIT](https://component-model.bytecodealliance.org/design/wit.html)
what types its functions have, and the plugin checks them against the
routine's declaration. A plain module (a "core module") doesn't, and is
refused.

In Rust, with `rustup target add wasm32-wasip2`:

`wit/world.wit`:

```wit
package example:text-tools;

world text-tools {
  export slug: func(title: option<string>) -> option<string>;
  export divide: func(a: s32, b: s32) -> result<s32, string>;
  record word { word: string, times: u32 }
  export words: func(text: string) -> list<word>;
}
```

`Cargo.toml`:

```toml
[package]
name = "text_tools"
version = "0.1.0"
edition = "2021"

[lib]
crate-type = ["cdylib"]

[dependencies]
wit-bindgen = "0.64.1"
```

`src/lib.rs`:

```rust
wit_bindgen::generate!({ world: "text-tools" });

struct TextTools;

impl Guest for TextTools {
    fn slug(title: Option<String>) -> Option<String> {
        let title = title?.to_lowercase();
        let words: Vec<&str> = title
            .split(|c: char| !c.is_alphanumeric())
            .filter(|w| !w.is_empty())
            .collect();
        Some(words.join("-"))
    }

    fn divide(a: i32, b: i32) -> Result<i32, String> {
        a.checked_div(b).ok_or_else(|| "can not divide".to_string())
    }

    fn words(text: String) -> Vec<Word> {
        let mut times = std::collections::BTreeMap::new();
        for word in text.split_whitespace() {
            *times.entry(word.to_string()).or_insert(0) += 1;
        }
        times
            .into_iter()
            .map(|(word, times)| Word { word, times })
            .collect()
    }
}

export!(TextTools);
```

`cargo build --release --target wasm32-wasip2` makes the component,
`target/wasm32-wasip2/release/text_tools.wasm`. Copy it into
`psm_library_dir` for `CREATE LIBRARY`.

```sql
CREATE FUNCTION divide(a INT, b INT) RETURNS INT NO SQL
  LANGUAGE Wasm USING (text_tools) EXTERNAL NAME 'divide';
CREATE FUNCTION words(t TEXT) RETURNS TABLE(word TEXT, times INT) NO SQL
  LANGUAGE Wasm USING (text_tools) EXTERNAL NAME 'words';
SELECT * FROM TABLE(words('to be or not to be')) AS w;
```

(Tested as it is here, with Rust 1.101.0 and `wit-bindgen` 0.64.1. The
server's own tests have components in the text format, so that they need no
toolchain.)

## The routine

- `EXTERNAL NAME` is the function's name as WIT has it, or
  `library.function` with the library's name or its `AS` name in `USING`.
  Without the library, only one in `USING` may have such a function.
- Only functions exported by the world itself are found, not those inside an
  interface it exports.
- A component may import only WASI (`wasi:...`); `CREATE LIBRARY` refuses
  one which imports anything else.
- The routine must say `NO SQL`: there is no SQL from Wasm yet. One which
  doesn't fails at its call.
- Types are checked at the first call in each statement, not at `CREATE`, as
  for each language's `EXTERNAL NAME`.

Code after `AS`, for a routine, a library or a block, is a component in
WebAssembly's text format. A routine's or a block's exports one function,
which is the routine:

```sql
CREATE FUNCTION twice(a INT) RETURNS INT NO SQL LANGUAGE Wasm AS $$
(component
  (core module $m
    (func (export "f") (param i32) (result i32)
      (i32.mul (local.get 0) (i32.const 2))))
  (core instance $i (instantiate $m))
  (func (export "twice") (param "a" s32) (result s32)
    (canon lift (core func $i "f"))))
$$;
```

## Values

Parameters are matched by their position; names are not compared.

| SQL | WIT |
|---|---|
| integer types, `BIT`, `YEAR` | `s8`, `s16`, `s32`, `s64`, `u8`, `u16`, `u32`, `u64` |
| `TINYINT`, `BOOLEAN` | those, or `bool` |
| `DOUBLE`, `FLOAT` | `f64`, `f32` |
| `CHAR`, `VARCHAR`, `TEXT`, `ENUM`, `SET`, `JSON` | `string` |
| `DECIMAL`, `DATE`, `TIME`, `DATETIME`, `TIMESTAMP`, `UUID`, `INET6` | `string`, as SQL writes them |
| `BINARY`, `VARBINARY`, `BLOB`, `VECTOR`, geometry | `list<u8>` |
| any of them which can be `NULL` | `option<...>` of the type |

Any other type, and any other pair, is an error which names the parameter.

- `NULL` for a parameter which is no `option` is an error.
- An integer which the WIT type can't hold is an error, as is a `DOUBLE` too
  large for an `f32`, and a result which is infinite or not a number. A
  result goes into its SQL type as any value does, by `sql_mode`.
- Text is converted from and to its character set.
- **Results**: one is the function's result, more are a `tuple`, none is
  none. A function's value comes first, then the `OUT` and `INOUT`
  parameters in their order. An `INOUT` is a parameter as well.
- **Errors**: the result, whatever it is, can be the first type of a
  `result<..., string>` (`result<_, string>` for none). Its error is an SQL
  error, SQLSTATE 45000 with the string as its message, and leaves the
  `OUT` variables as they were.
- **`RETURNS TABLE`** is a `list` of a `record`. The fields go to the
  columns of their names, with `-` in a field's name as `_`, or in their
  order if not all have a column.

## Sessions

A session has an instance of each library it uses, made at the first call:
what a component keeps in its memory is there at the session's next call,
from any of its routines with that library, and no other session sees it. A
routine with code after `AS` has an instance of its own. The instance, and
its memory, is gone

- when the session ends, or its fence process does, as after a `KILL`;
- after a trap: a panic in Rust, a division by zero, too deep a recursion.
  The call is an error which names the trap, and the next one starts afresh.
  The same goes for a component which ends itself with an exit status;
- when the library is created or optimized again: the next statement of
  each session has the new one;
- for code after `AS`, when the session has used eight others since.

## What a component can reach

Nothing of the machine: no files, no environment, no arguments, no network.
WASI gives it clocks and random numbers, so a routine is `DETERMINISTIC`
only if its author knows it is. What it writes to its standard output and
error goes to the server's error log, a line for each line, as `Wasm: ...`.
A panic's message is there.

`wasm_memory_limit`, a session variable, is the most bytes a memory of a
component may have, 64 MB by default and 0 for no limit. It counts when an
instance is made, so a change is for the next one. It is for each memory: a
component compiled from one program has one, and an instance can have 4. It
can have 16 tables, of 100,000 elements each. Each instance of a session,
one for each library and each routine with code after `AS`, has these
limits for itself.

There is no limit of time but the server's: `max_statement_time` and `KILL`
answer at once, and the fence process is ended.

## Libraries

`CREATE LIBRARY` compiles a component for the server's machine, from a
binary `.wasm` file in `psm_library_dir` or the text format after `AS`, and
keeps the result in `<psm_cache_dir>/wasm/<db>.<name>.<version>`, where the
version is that of the library's definition. A session opens that file, which
takes well under a millisecond, and compiles nothing.
`OPTIMIZE LIBRARY` compiles the file as it is now, and an error leaves what
was there. A compiled file which is missing, damaged or of another Wasmtime,
as after an upgrade, is made again when a routine needs it, and so is one of
another version of the library. Making one removes those of older versions.

These files are native code which the fence processes run. Nobody but the
user of the fence processes can write them, or should be able to: keep
`psm_cache_dir` that way, or with fence processes of another user their
`psm_fenced_cache_dir` or `--cache-dir`. Such a user is worth having for
Wasm, whose components a DBA can hardly check: should one get out of
Wasmtime, it is then not the server's user. See "Fenced routines as another
user" in `WL820.md`.

## Limits

- Unix only, as fenced routines are; tested on Linux.
- No SQL, and no result sets of a procedure.
- 2.5 MB for one binary value, in and out: Wasmtime's C API passes a
  `list<u8>` byte by byte. Text can have up to 128 MB, but a component has a
  copy of it in its memory, which `wasm_memory_limit` keeps at 64 MB.
- All rows of a table function are in memory at once, and Wasmtime limits
  how much a call returns: 1,000,000 rows of a number and a short text with
  version 48, and 640,000 with 52. More is an error.
- After a `KILL`, a loop in a component goes on in its process until
  `psm_fence_kill_timeout` ends it, 5 seconds by default, with a warning in
  the error log.
- What a call writes to its standard output and error is in the error log
  when the call returns: at most 1000 lines of each, and none if the call was
  ended by `KILL` or `max_statement_time`.

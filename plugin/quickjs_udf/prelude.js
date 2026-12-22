/*
  Copyright (c) 2007-2026 Antony T Curtis

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; version 2 of the License.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 31 Milk Street, # 960789, Boston, MA 02196 USA
*/

/*
  The objects a routine sees besides those of the language: run once in
  each new context, with the native functions of the C core, which no
  routine gets to see. What it makes is frozen, so a routine can not
  change what other code relies on. It returns the helpers which the core
  uses to convert values, which no routine sees either.
*/
(function (native) {
  "use strict";

  const LOG_NOTE = 0, LOG_WARNING = 1, LOG_ERROR = 2;

  /*
    The callbacks of a FinalizationRegistry run when the garbage is
    collected, in whichever routine of the session that is
  */
  delete globalThis.FinalizationRegistry;

  /* Taken now, before a routine can replace them */
  const parse = JSON.parse, stringify = JSON.stringify;
  const SetClass = Set, DateClass = Date, ArrayBufferClass = ArrayBuffer;
  const isView = ArrayBuffer.isView;
  const getTime = Function.prototype.call.bind(Date.prototype.getTime);
  const slice = Function.prototype.call.bind(ArrayBuffer.prototype.slice);

  /* A value as the console writes it */
  function text(value) {
    if (typeof value === "string")
      return value;
    try {
      if (value instanceof Error)
        return value.stack ? `${value.name}: ${value.message}\n${value.stack}`
                           : `${value.name}: ${value.message}`;
      if (typeof value === "object" && value !== null) {
        const json = JSON.stringify(value);
        if (json !== undefined)
          return json;
      }
      return String(value);
    } catch (e) {
      return Object.prototype.toString.call(value);
    }
  }

  function writer(level) {
    return function (...values) { native.log(level, values.map(text).join(" ")); };
  }

  /* Into the server's error log */
  const console = {
    log: writer(LOG_NOTE),
    info: writer(LOG_NOTE),
    debug: writer(LOG_NOTE),
    warn: writer(LOG_WARNING),
    error: writer(LOG_ERROR),
    clear() { }
  };

  /*
    An error of SQL: of a statement that failed, or one a routine throws,
    which, not caught, the caller gets as SIGNAL gives it. Without a number
    it is 1644, as SIGNAL's is.
  */
  class SqlError extends Error {
    constructor(sqlState, message, errorNumber) {
      super(message === undefined ? "" : String(message));
      const code = errorNumber === undefined ? 1644 : Number(errorNumber);
      if (!Number.isFinite(code))
        throw new TypeError("the number of a SqlError must be a finite number");
      if (!Number.isInteger(code) || code < 1 || code > 65535)
        throw new RangeError("the number of a SqlError must be from 1 to 65535");
      const state = String(sqlState);
      if (state.length !== 5)
        throw new TypeError("the SQLSTATE of a SqlError has 5 characters");
      this.sqlState = state;
      this.code = code;
    }
  }
  Object.defineProperty(SqlError.prototype, "name", {
    value: "SqlError", writable: false, enumerable: false, configurable: false });

  /* The type of a column, as Column.getType() gives it */
  const Type = {
    BIT: "BIT", TINYINT: "TINYINT", SMALLINT: "SMALLINT",
    MEDIUMINT: "MEDIUMINT", INT: "INT", BIGINT: "BIGINT", FLOAT: "FLOAT",
    DECIMAL: "DECIMAL", DOUBLE: "DOUBLE", JSON: "JSON", STRING: "STRING",
    BYTES: "BYTES", TIME: "TIME", DATE: "DATE", DATETIME: "DATETIME",
    TIMESTAMP: "TIMESTAMP", YEAR: "YEAR", SET: "SET", ENUM: "ENUM",
    GEOMETRY: "GEOMETRY"
  };
  /* By the field types of the protocol */
  const fieldTypes = {
    0: Type.DECIMAL, 1: Type.TINYINT, 2: Type.SMALLINT, 3: Type.INT,
    4: Type.FLOAT, 5: Type.DOUBLE, 7: Type.TIMESTAMP, 8: Type.BIGINT,
    9: Type.MEDIUMINT, 10: Type.DATE, 11: Type.TIME, 12: Type.DATETIME,
    13: Type.YEAR, 14: Type.DATE, 16: Type.BIT, 17: Type.TIMESTAMP,
    18: Type.DATETIME, 19: Type.TIME, 245: Type.JSON, 246: Type.DECIMAL,
    247: Type.ENUM, 248: Type.SET, 255: Type.GEOMETRY
  };
  const UNSIGNED_FLAG = 32, ZEROFILL_FLAG = 64, ENUM_FLAG = 256,
        SET_FLAG = 2048, BINARY_CHARSET = 63;

  function typeOf(field) {
    if (field.format === "json")
      return Type.JSON;
    if (field.flags & ENUM_FLAG)
      return Type.ENUM;
    if (field.flags & SET_FLAG)
      return Type.SET;
    const type = fieldTypes[field.type];
    if (type)
      return type;
    return field.charsetnr === BINARY_CHARSET ? Type.BYTES : Type.STRING;
  }

  /* A column of a result, from what the protocol tells of it */
  class Column {
    #field;
    constructor(field) { this.#field = field; }
    getColumnLabel() { return this.#field.name; }
    getColumnName() { return this.#field.orgName; }
    getTableLabel() { return this.#field.table; }
    getTableName() { return this.#field.orgTable; }
    getSchemaName() { return this.#field.schema; }
    getType() { return typeOf(this.#field); }
    getLength() { return this.#field.length; }
    getFractionalDigits() { return this.#field.decimals; }
    isNumberSigned() { return !(this.#field.flags & UNSIGNED_FLAG); }
    isZeroFill() { return !!(this.#field.flags & ZEROFILL_FLAG); }
  }

  /*
    A row: its values by position, row[2], or by the column's label,
    row.name or row["name"]. The first column of a label wins.
  */
  const NAMES = Symbol("names"), VALUES = Symbol("values");
  const index = /^(0|[1-9][0-9]*)$/;
  class Row {
    constructor(names, values) { this[NAMES] = names; this[VALUES] = values; }
    getField(name) {
      if (typeof name === "number")
        return this[VALUES][name];
      const i = this[NAMES].indexOf(String(name));
      return i < 0 ? undefined : this[VALUES][i];
    }
    getLength() { return this[VALUES].length; }
    toArray() { return [...this[VALUES]]; }
  }
  const rowHandler = {
    get(target, key, receiver) {
      if (typeof key !== "string" || key in Row.prototype)
        return Reflect.get(target, key, receiver);
      if (index.test(key))
        return target[VALUES][+key];
      const i = target[NAMES].indexOf(key);
      return i < 0 ? undefined : target[VALUES][i];
    },
    has(target, key) {
      if (typeof key !== "string")
        return key in target;
      return target[NAMES].includes(key) ||
             (index.test(key) && +key < target[VALUES].length);
    },
    set() { return false; },
    deleteProperty() { return false; },
    defineProperty() { return false; },
    /* For JSON.stringify() and Object.keys(): the labels */
    ownKeys(target) {
      return [...new SetClass(target[NAMES])].concat(
        Reflect.ownKeys(target).filter((k) => typeof k === "symbol"));
    },
    getOwnPropertyDescriptor(target, key) {
      if (typeof key !== "string")
        return Reflect.getOwnPropertyDescriptor(target, key);
      const i = target[NAMES].indexOf(key);
      if (i < 0)
        return undefined;
      return { value: target[VALUES][i], writable: false, enumerable: true,
               configurable: true };
    }
  };

  /* How values of SQL become values of JavaScript */
  const IntegerType = { BIGINT: "BIGINT", STRING: "STRING",
                        UNSAFE_BIGINT: "UNSAFE_BIGINT",
                        UNSAFE_STRING: "UNSAFE_STRING" };
  const DecimalType = { STRING: "STRING", NUMBER: "NUMBER" };
  /* The numbers of the C core for them */
  const integerCodes = { BIGINT: 0, STRING: 1, UNSAFE_BIGINT: 2, UNSAFE_STRING: 3 };
  const decimalCodes = { STRING: 0, NUMBER: 1 };

  const defaults = Object.freeze({ passResultToClient: false,
                                   charsetName: "utf8mb4",
                                   integerType: IntegerType.UNSAFE_STRING,
                                   decimalType: DecimalType.STRING });
  const checks = {
    passResultToClient: (v) => typeof v === "boolean",
    charsetName: (v) => typeof v === "string" && v.length > 0,
    integerType: (v) => Object.hasOwn(integerCodes, v),
    decimalType: (v) => Object.hasOwn(decimalCodes, v)
  };

  /* Options over others, each checked; an object frozen */
  function withOptions(base, options) {
    if (options === undefined || options === null)
      return base;
    if (typeof options !== "object")
      throw new TypeError("the options are an object");
    const merged = { ...base };
    for (const [name, value] of Object.entries(options)) {
      if (!Object.hasOwn(checks, name))
        throw new TypeError(`there is no option ${name}`);
      if (!checks[name](value))
        throw new TypeError(`${String(value)} is not a value of the option ${name}`);
      merged[name] = value;
    }
    return Object.freeze(merged);
  }

  /* What session.setOptions() sets, for the rest of the call */
  let sessionOptions = defaults, optionsCall = -1;
  function currentOptions() {
    const call = native.call();
    if (call !== optionsCall) {
      sessionOptions = defaults;
      optionsCall = call;
    }
    return sessionOptions;
  }

  const charsetOf = (options) =>
    options.charsetName === "utf8mb4" ? undefined : options.charsetName;

  /* What a statement gives: a SqlResult, or nothing when it is passed on */
  function resultOf(result, options) {
    if (options.passResultToClient) {
      try {
        native.sendResult(result);
      } finally {
        native.free(result);
      }
      return undefined;
    }
    return new SqlResult(result, options);
  }

  /* All a statement sent: its result sets, then its status and warnings */
  class SqlResult {
    #result;
    #integer;
    #decimal;
    #names = null;
    #columns = null;
    #closed = false;
    constructor(result, options) {
      this.#result = result;
      this.#integer = integerCodes[options.integerType];
      this.#decimal = decimalCodes[options.decimalType];
    }
    #native() {
      if (this.#closed)
        throw new TypeError("the result is closed");
      return this.#result;
    }
    #labels() {
      if (this.#names === null)
        this.#names = native.fields(this.#native()).map((f) => f.name);
      return this.#names;
    }
    fetchOne() {
      const values = native.fetch(this.#native(), this.#integer, this.#decimal);
      if (values === null)
        return undefined;
      return new Proxy(new Row(this.#labels(), values), rowHandler);
    }
    fetchAll() {
      const rows = [];
      for (let row; (row = this.fetchOne()) !== undefined; )
        rows.push(row);
      return rows;
    }
    close() {
      if (!this.#closed) {
        native.free(this.#result);
        this.#closed = true;
      }
    }
    hasData() { return native.info(this.#native()).hasData; }
    nextResult() {
      this.#names = null;
      this.#columns = null;
      return native.next(this.#native());
    }
    getColumns() {
      if (this.#columns === null)
        this.#columns = native.fields(this.#native()).map((f) => new Column(f));
      return [...this.#columns];
    }
    getColumnNames() { return [...this.#labels()]; }
    getColumnCount() { return this.#labels().length; }
    getAffectedItemsCount() { return native.info(this.#native()).affected; }
    getAutoIncrementValue() { return native.info(this.#native()).insertId; }
    getWarnings() {
      return native.warnings(this.#native()).map((w) => Object.freeze(w));
    }
    getWarningsCount() { return native.info(this.#native()).warningCount; }
    /* As the client tells it: the seconds, with "sec" after them */
    getExecutionTime() {
      return `${native.info(this.#native()).seconds.toFixed(4)} sec`;
    }
  }

  /* session.sql(): a statement, run by execute() */
  class SqlExecute {
    #query;
    #options;
    constructor(query, options) {
      this.#query = String(query);
      this.#options = withOptions(currentOptions(), options);
    }
    execute() {
      return resultOf(native.query(this.#query, charsetOf(this.#options)),
                      this.#options);
    }
    getOption(name) { return this.#options[name]; }
  }

  /*
    A statement prepared on the server. Values stay bound: bind() sets them
    from the first marker on, so a later bind() can give fewer.
  */
  class PreparedStatement {
    #stmt;
    #count;
    #options;
    #values = [];
    #closed = false;
    constructor(query, options) {
      this.#options = withOptions(currentOptions(), options);
      this.#stmt = native.prepare(String(query), charsetOf(this.#options));
      this.#count = native.paramCount(this.#stmt);
    }
    #check() {
      if (this.#closed)
        throw new TypeError("the prepared statement is deallocated");
    }
    bind(...values) {
      this.#check();
      if (values.length > this.#count)
        throw new TypeError(`${values.length} values for ${this.#count} markers`);
      for (const value of values)
        if (typeof value === "function" || typeof value === "symbol")
          throw new TypeError(`a ${typeof value} can not be bound`);
      values.forEach((value, i) => { this.#values[i] = value; });
      return this;
    }
    execute() {
      this.#check();
      if (this.#values.length < this.#count)
        throw new TypeError(`${this.#values.length} values for ${this.#count} markers`);
      return resultOf(native.execute(this.#stmt, this.#values,
                                     charsetOf(this.#options)),
                      this.#options);
    }
    deallocate() {
      if (!this.#closed) {
        native.close(this.#stmt);
        this.#closed = true;
      }
    }
    getOption(name) { return this.#options[name]; }
  }

  /* A name for SQL: in backquotes, a backquote in it doubled */
  const quoteName = (name) => "`" + String(name).replace(/`/g, "``") + "`";

  /*
    The statements the API runs itself: their results are never passed on
    to the caller, whatever the routine set.
  */
  function internal(query, params) {
    const options = withOptions(currentOptions(), { passResultToClient: false });
    const statement = new PreparedStatement(query, options);
    try {
      return statement.bind(...(params || [])).execute();
    } finally {
      statement.deallocate();
    }
  }

  /* The first value of the first row, or undefined without a row */
  function value(query, params) {
    const result = internal(query, params);
    try {
      const row = result.fetchOne();
      return row === undefined ? undefined : row[0];
    } finally {
      result.close();
    }
  }

  /* All the first values */
  function values(query, params) {
    const result = internal(query, params);
    try {
      return result.fetchAll().map((row) => row[0]);
    } finally {
      result.close();
    }
  }

  /*
    An OUT or INOUT argument of a procedure, made only by mariadb.arg():
    val is what goes in, and what came out after the call.
  */
  const args = new WeakSet();
  function arg(val) {
    const made = Object.seal({ val });
    args.add(made);
    return made;
  }

  /*
    A routine of a schema, called as a JavaScript function. An argument of
    mariadb.arg() goes through a session variable of its own, set before
    the call and read after it; the name has the number of the call of the
    routine which made it, which no routine it calls shares.
  */
  let argCount = 0;
  function routine(schema, name, isProcedure) {
    const target = quoteName(schema) + "." + quoteName(name);
    let closed = false;
    function call(...values) {
      if (closed)
        throw new TypeError(`${schema}.${name} is closed`);
      const names = values.map((v) =>
        args.has(v) ? quoteName(`_js_arg_${native.call()}_${++argCount}`) : null);
      const markers = names.map((n) => n === null ? "?" : "@" + n).join(", ");
      const params = values.filter((v, i) => names[i] === null);
      names.forEach((n, i) => {
        if (n !== null)
          internal(`SET @${n} = ?`, [values[i].val]).close();
      });
      try {
        if (!isProcedure)
          return value(`SELECT ${target}(${markers})`, params);
        const statement = new PreparedStatement(`CALL ${target}(${markers})`);
        try {
          return statement.bind(...params).execute();
        } finally {
          statement.deallocate();
        }
      } finally {
        names.forEach((n, i) => {
          if (n !== null) {
            if (isProcedure)
              values[i].val = value(`SELECT @${n}`);
            internal(`SET @${n} = NULL`).close();
          }
        });
      }
    }
    call.close = function () {
      if (closed)
        throw new TypeError(`${schema}.${name} is already closed`);
      closed = true;
    };
    return Object.freeze(call);
  }

  /* A table or view of a schema */
  class Table {
    #schema;
    #name;
    constructor(schema, name) { this.#schema = schema; this.#name = String(name); }
    getName() { return this.#name; }
    getSchema() { return this.#schema; }
    getSession() { return sessionProxy; }
    existsInDatabase() {
      return value("SELECT COUNT(*) FROM information_schema.TABLES " +
                   "WHERE TABLE_SCHEMA = ? AND TABLE_NAME = ?",
                   [this.#schema.getName(), this.#name]) > 0;
    }
    isView() {
      return value("SELECT COUNT(*) FROM information_schema.TABLES " +
                   "WHERE TABLE_SCHEMA = ? AND TABLE_NAME = ? AND " +
                   "TABLE_TYPE = 'VIEW'",
                   [this.#schema.getName(), this.#name]) > 0;
    }
    count() {
      return value(`SELECT COUNT(*) FROM ${quoteName(this.#schema.getName())}.` +
                   quoteName(this.#name));
    }
  }

  /* A schema of the server */
  class Schema {
    #name;
    constructor(name) { this.#name = String(name); }
    getName() { return this.#name; }
    getSchema() { return this; }
    getSession() { return sessionProxy; }
    existsInDatabase() {
      return value("SELECT COUNT(*) FROM information_schema.SCHEMATA " +
                   "WHERE SCHEMA_NAME = ?", [this.#name]) > 0;
    }
    getTable(name) { return new Table(this, name); }
    getTables() {
      return values("SELECT TABLE_NAME FROM information_schema.TABLES " +
                    "WHERE TABLE_SCHEMA = ? ORDER BY TABLE_NAME", [this.#name])
             .map((name) => new Table(this, name));
    }
    getFunction(name) { return routine(this.#name, String(name), false); }
    getProcedure(name) { return routine(this.#name, String(name), true); }
  }

  /* A savepoint without a name gets one, for the rest of the call */
  let savepoints = 0;
  function savepointName(name) {
    if (typeof name !== "string" || name.length === 0)
      throw new TypeError("a savepoint has a name");
    return quoteName(name);
  }

  /*
    The session of the caller, which the routine's SQL runs in. Any other
    name is a session variable: reading it reads the variable, setting it
    sets the variable.
  */
  const session = {
    sql(query, options) { return new SqlExecute(query, options); },
    prepare(query, options) { return new PreparedStatement(query, options); },
    runSql(query, params, options) {
      if (params === undefined || params === null ||
          (Array.isArray(params) && params.length === 0))
        return new SqlExecute(query, options).execute();
      if (!Array.isArray(params))
        throw new TypeError("the parameters of runSql() are an array");
      const statement = new PreparedStatement(query, options);
      try {
        return statement.bind(...params).execute();
      } finally {
        statement.deallocate();
      }
    },
    setOptions(options) { sessionOptions = withOptions(currentOptions(), options); },
    getOption(name) { return currentOptions()[name]; },
    quoteName,
    getDefaultSchema() {
      const name = value("SELECT DATABASE()");
      return name === null ? null : new Schema(name);
    },
    getSchema(name) {
      const schema = new Schema(name);
      if (!schema.existsInDatabase())
        throw new SqlError("42000", `Unknown database '${schema.getName()}'`, 1049);
      return schema;
    },
    getSchemas() {
      return values("SELECT SCHEMA_NAME FROM information_schema.SCHEMATA " +
                    "ORDER BY SCHEMA_NAME").map((name) => new Schema(name));
    },
    createSchema(name) {
      internal(`CREATE DATABASE ${quoteName(name)}`).close();
      return new Schema(name);
    },
    dropSchema(name) { internal(`DROP DATABASE ${quoteName(name)}`).close(); },
    startTransaction() { internal("START TRANSACTION").close(); },
    commit() { internal("COMMIT").close(); },
    rollback() { internal("ROLLBACK").close(); },
    setSavepoint(name) {
      if (name === undefined)
        name = `js_savepoint_${++savepoints}`;
      internal(`SAVEPOINT ${savepointName(name)}`).close();
      return name;
    },
    releaseSavepoint(name) {
      internal(`RELEASE SAVEPOINT ${savepointName(name)}`).close();
    },
    rollbackTo(name) {
      internal(`ROLLBACK TO SAVEPOINT ${savepointName(name)}`).close();
    },
    /* Without a value, whether autocommit is on, as 1 or 0 */
    autocommit(on) {
      if (on === undefined)
        return Number(value("SELECT @@autocommit"));
      internal("SET autocommit = ?", [on ? 1 : 0]).close();
    }
  };
  for (const member of Object.values(session))
    Object.freeze(member);
  Object.freeze(session);
  const sessionProxy = new Proxy(session, {
    get(target, key, receiver) {
      if (typeof key !== "string" || key in target)
        return Reflect.get(target, key, receiver);
      const v = value(`SELECT @${quoteName(key)}`);
      return v === undefined ? null : v;
    },
    set(target, key, v) {
      if (typeof key !== "string" || key in target)
        return false;
      internal(`SET @${quoteName(key)} = ?`, [v]).close();
      return true;
    }
  });

  /* As MySQL's IS_UUID(): 1, 0, or null for null */
  const uuid = /^(\{[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\}|[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}|[0-9a-f]{32})$/i;

  const mariadb = {
    SQLError: SqlError, Type, IntegerType, DecimalType, arg,
    rand: () => value("SELECT RAND()"),
    sleep: (seconds) => value("SELECT SLEEP(?)", [seconds]),
    uuid: () => value("SELECT UUID()"),
    isUUID(v) {
      if (v === null || v === undefined)
        return null;
      return uuid.test(String(v)) ? 1 : 0;
    }
  };

  for (const cls of [SqlError, Column, Row, SqlResult, SqlExecute,
                     PreparedStatement, Table, Schema]) {
    Object.freeze(cls.prototype);
    Object.freeze(cls);
  }
  Object.freeze(rowHandler);
  for (const [name, value] of [["console", console], ["mariadb", mariadb],
                               ["session", sessionProxy],
                               ["SqlError", SqlError]]) {
    /* The session's members were frozen with it */
    if (typeof value === "object" && value !== sessionProxy) {
      for (const member of Object.values(value))
        Object.freeze(member);
      Object.freeze(value);
    }
    Object.defineProperty(globalThis, name, {
      value, writable: false, enumerable: false, configurable: false });
  }
  /* For code written for MySQL */
  Object.defineProperty(globalThis, "mysql", {
    value: mariadb, writable: false, enumerable: false, configurable: false });

  /* JSON without a Date in it; JSON.stringify() refuses a BigInt itself */
  function noDate(key, value) {
    if (this[key] instanceof DateClass)
      throw new TypeError("a Date can not be stored as JSON");
    return value;
  }

  return Object.freeze({
    SqlError,
    parseJSON: (text) => parse(text),
    jsonText(value) {
      const text = stringify(value, noDate);
      if (text === undefined)
        throw new TypeError(`a ${typeof value} can not be stored as JSON`);
      return text;
    },
    newSet: (text) => new SetClass(text === "" ? [] : text.split(",")),
    setText: (value) => value instanceof SetClass ? [...value].join(",") : undefined,
    dateTime: (value) => value instanceof DateClass ? getTime(value) : undefined,
    bytes(value) {
      if (value instanceof ArrayBufferClass)
        return value;
      if (isView(value))
        return slice(value.buffer, value.byteOffset, value.byteOffset + value.byteLength);
      return undefined;
    }
  });
})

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

  /* All a statement sent: its result sets, then its status and warnings */
  class SqlResult {
    #result;
    #names = null;
    #columns = null;
    #closed = false;
    constructor(result) { this.#result = result; }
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
      const values = native.fetch(this.#native());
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
      this.#options = Object.freeze({ ...options });
    }
    execute() { return new SqlResult(native.query(this.#query)); }
    getOption(name) { return this.#options[name]; }
  }

  /* The session of the caller, which the routine's SQL runs in */
  const session = {
    sql(query, options) { return new SqlExecute(query, options); },
    runSql(query, params, options) {
      if (params !== undefined && !(Array.isArray(params) && params.length === 0))
        throw new TypeError("runSql() takes no parameters");
      return new SqlExecute(query, options).execute();
    }
  };

  const mariadb = { SQLError: SqlError, Type };

  for (const cls of [SqlError, Column, Row, SqlResult, SqlExecute]) {
    Object.freeze(cls.prototype);
    Object.freeze(cls);
  }
  Object.freeze(rowHandler);
  for (const [name, value] of [["console", console], ["mariadb", mariadb],
                               ["session", session], ["SqlError", SqlError]]) {
    if (typeof value === "object") {
      for (const member of Object.values(value))
        Object.freeze(member);
      Object.freeze(value);
    }
    Object.defineProperty(globalThis, name, {
      value, writable: false, enumerable: false, configurable: false });
  }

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

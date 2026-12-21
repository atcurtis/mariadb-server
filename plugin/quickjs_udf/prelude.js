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
  change what other code relies on.
*/
(function (native) {
  "use strict";

  const LOG_NOTE = 0, LOG_WARNING = 1, LOG_ERROR = 2;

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

  const mariadb = { };

  for (const [name, value] of [["console", console], ["mariadb", mariadb]]) {
    for (const member of Object.values(value))
      Object.freeze(member);
    Object.freeze(value);
    Object.defineProperty(globalThis, name, {
      value, writable: false, enumerable: false, configurable: false });
  }
})

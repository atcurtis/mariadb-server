# Copyright (c) 2007-2026 Antony T Curtis
#
# This program is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; version 2 of the License.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program; if not, write to the Free Software
# Foundation, Inc., 31 Milk Street, # 960789, Boston, MA 02196 USA

# The plugin QuickJS: the JavaScript language, on QuickJS as the
# distribution packages it (libquickjs): its header and its static library,
# nothing built here.

MACRO(PSM_QUICKJS_SKIP reason)
  MESSAGE(STATUS "psm_quickjs is not built: ${reason}")
  IF(PLUGIN_PSM_QUICKJS STREQUAL "YES")
    MESSAGE(FATAL_ERROR "psm_quickjs: ${reason}")
  ENDIF()
  RETURN()
ENDMACRO()

IF(NOT UNIX OR NOT TARGET libmariadb)
  PSM_QUICKJS_SKIP("it needs a Unix and the client library")
ENDIF()

FIND_PATH(QUICKJS_INCLUDE_DIR quickjs/quickjs.h)
FIND_LIBRARY(QUICKJS_LIBRARY NAMES libquickjs.a PATH_SUFFIXES quickjs)
IF(NOT QUICKJS_INCLUDE_DIR OR NOT QUICKJS_LIBRARY)
  PSM_QUICKJS_SKIP("QuickJS (libquickjs) not found")
ENDIF()

# 2025.04.26 is the oldest version this is tested with. Its quickjs.h
# declares JS_PromiseState(), which the plugin needs and which 2021.03.27,
# the version before it in the distributions, does not have.
# The library is compiled as for an executable (-fPIE): it links into a
# shared object only when its symbols stay local to that object, which
# --exclude-libs does, so the check links a shared object in the same way.
INCLUDE(CheckCSourceCompiles)
SET(CMAKE_REQUIRED_INCLUDES ${QUICKJS_INCLUDE_DIR})
SET(CMAKE_REQUIRED_FLAGS "-fPIC")
SET(CMAKE_REQUIRED_LINK_OPTIONS "-shared;-Wl,--exclude-libs,libquickjs.a")
SET(CMAKE_REQUIRED_LIBRARIES ${QUICKJS_LIBRARY} m ${CMAKE_DL_LIBS} pthread)
CHECK_C_SOURCE_COMPILES("
#include <quickjs/quickjs.h>
int psm_quickjs_probe(JSContext *ctx, JSValue p)
{ return (int) JS_PromiseState(ctx, p); }
int main(void) { return JS_NewRuntime() == 0; }"
  HAVE_QUICKJS_2025)
UNSET(CMAKE_REQUIRED_INCLUDES)
UNSET(CMAKE_REQUIRED_FLAGS)
UNSET(CMAKE_REQUIRED_LINK_OPTIONS)
UNSET(CMAKE_REQUIRED_LIBRARIES)
IF(NOT HAVE_QUICKJS_2025)
  PSM_QUICKJS_SKIP("QuickJS is older than 2025.04.26, or does not link into a plugin")
ENDIF()

# The prelude goes into the plugin as a string; cmake runs again when it
# changes
SET(PRELUDE ${CMAKE_CURRENT_SOURCE_DIR}/prelude.js)
SET_PROPERTY(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PRELUDE})
FILE(READ ${PRELUDE} PRELUDE_HEX HEX)
STRING(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," PRELUDE_BYTES
       "${PRELUDE_HEX}")
FILE(WRITE ${CMAKE_CURRENT_BINARY_DIR}/prelude.h.tmp
     "/* Made by cmake from prelude.js */\n"
     "static const char prelude_source[]= {${PRELUDE_BYTES} 0};\n")
CONFIGURE_FILE(${CMAKE_CURRENT_BINARY_DIR}/prelude.h.tmp
               ${CMAKE_CURRENT_BINARY_DIR}/prelude.h COPYONLY)

MYSQL_ADD_PLUGIN(psm_quickjs quickjs_udf.c js_values.c js_sql.c js_library.c js_store.c
  LINK_LIBRARIES libmariadb ${QUICKJS_LIBRARY} m ${CMAKE_DL_LIBS}
  MODULE_ONLY MODULE_OUTPUT_NAME "psm_quickjs" COMPONENT quickjs-psm)

IF(TARGET psm_quickjs)
  TARGET_INCLUDE_DIRECTORIES(psm_quickjs BEFORE PRIVATE
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_BINARY_DIR}/libmariadb/include
    ${CMAKE_SOURCE_DIR}/libmariadb/include
    ${QUICKJS_INCLUDE_DIR})
  # QuickJS stays inside the plugin, and the client library can not be
  # loaded a second time without a leak
  SET_PROPERTY(TARGET psm_quickjs APPEND_STRING PROPERTY
               LINK_FLAGS " -Wl,--exclude-libs,libquickjs.a")
  IF(CMAKE_SYSTEM_NAME MATCHES "Linux|FreeBSD|SunOS")
    SET_PROPERTY(TARGET psm_quickjs APPEND_STRING PROPERTY
                 LINK_FLAGS " -Wl,-z,nodelete")
  ENDIF()
ENDIF()

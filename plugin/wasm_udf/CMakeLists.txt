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


# The plugin Wasm: routines which are components of WebAssembly, run by
# Wasmtime, whose C library must be here already: nothing is fetched or
# built for it, and without it there is no plugin.

MACRO(PSM_WASM_SKIP reason)
  MESSAGE(STATUS "psm_wasm is not built: ${reason}")
  IF(PLUGIN_PSM_WASM STREQUAL "YES")
    MESSAGE(FATAL_ERROR "psm_wasm: ${reason}")
  ENDIF()
  RETURN()
ENDMACRO()

IF(NOT UNIX)
  PSM_WASM_SKIP("its routines only run fenced, which needs a Unix")
ENDIF()

FIND_PATH(WASMTIME_INCLUDE_DIR wasmtime.h)
FIND_LIBRARY(WASMTIME_LIBRARY NAMES libwasmtime.a)
IF(NOT WASMTIME_INCLUDE_DIR OR NOT WASMTIME_LIBRARY)
  PSM_WASM_SKIP("no Wasmtime C library")
ENDIF()

# Wasmtime's headers use static_assert() of C11, and the server is C99
SET(CMAKE_C_STANDARD 11)

# Wasmtime can be built without what the plugin needs, as the library in
# min/ of its own releases is; the headers are the same, so the check links
INCLUDE(CheckCSourceCompiles)
SET(CMAKE_REQUIRED_INCLUDES ${WASMTIME_INCLUDE_DIR})
SET(CMAKE_REQUIRED_LIBRARIES ${WASMTIME_LIBRARY} m ${CMAKE_DL_LIBS} pthread)
CHECK_C_SOURCE_COMPILES("
#include <wasmtime.h>
#if WASMTIME_VERSION_MAJOR < 48
#error too old
#endif
int main(void)
{
  wasm_byte_vec_t binary;
  wasmtime_component_t *component;
  wasm_engine_t *engine= wasm_engine_new();
  wasmtime_component_linker_t *linker= wasmtime_component_linker_new(engine);
  return wasmtime_wat2wasm(\"\", 0, &binary) ||
         wasmtime_component_linker_add_wasip2(linker) ||
         wasmtime_component_new(engine, 0, 0, &component);
}" HAVE_WASMTIME_48)
# Version 49 changed how a component's imports and exports are listed
CHECK_C_SOURCE_COMPILES("
#include <wasmtime.h>
int main(void)
{ wasmtime_component_extern_delete((wasmtime_component_extern_t *) 0);
  return 0; }" WASMTIME_EXTERN_ITEMS)
UNSET(CMAKE_REQUIRED_INCLUDES)
UNSET(CMAKE_REQUIRED_LIBRARIES)
IF(NOT HAVE_WASMTIME_48)
  PSM_WASM_SKIP("Wasmtime is older than 48, or lacks its compiler, components, WASI or the text format")
ENDIF()

MYSQL_ADD_PLUGIN(psm_wasm wasm_udf.c wasm_library.c wasm_bind.c
    wasm_values.c
  LINK_LIBRARIES ${WASMTIME_LIBRARY} m ${CMAKE_DL_LIBS}
  MODULE_ONLY MODULE_OUTPUT_NAME "psm_wasm" COMPONENT wasm-psm)

IF(TARGET psm_wasm)
  TARGET_INCLUDE_DIRECTORIES(psm_wasm PRIVATE ${WASMTIME_INCLUDE_DIR})
  IF(WASMTIME_EXTERN_ITEMS)
    TARGET_COMPILE_DEFINITIONS(psm_wasm PRIVATE WASMTIME_EXTERN_ITEMS)
  ENDIF()
  # Wasmtime stays inside the plugin, and its threads and signal handlers
  # outlive the plugin's deinit
  SET_PROPERTY(TARGET psm_wasm APPEND_STRING PROPERTY
               LINK_FLAGS " -Wl,--exclude-libs,libwasmtime.a")
  IF(CMAKE_SYSTEM_NAME MATCHES "Linux|FreeBSD|SunOS")
    SET_PROPERTY(TARGET psm_wasm APPEND_STRING PROPERTY
                 LINK_FLAGS " -Wl,-z,nodelete")
  ENDIF()
ENDIF()

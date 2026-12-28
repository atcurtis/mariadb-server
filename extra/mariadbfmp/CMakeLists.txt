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

# mariadbfmp: the fence process, which runs fenced routines of one language
# for the server, see fmp.h. It is on Unix only, as the socket pair is.

# The names of every service of the server, so that a plugin which needs one
# the fence process doesn't have is refused, and none can be missed.
SET(services_inl ${CMAKE_SOURCE_DIR}/sql/sql_plugin_services.inl)
SET_PROPERTY(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${services_inl})
FILE(STRINGS ${services_inl} service_lines
     REGEX "^[ \t]*{ \"[a-z0-9_]+\",[ \t]*VERSION_")
SET(services_list "")
FOREACH(line ${service_lines})
  STRING(REGEX REPLACE "^[ \t]*{ (\"[a-z0-9_]+\").*" "\\1" name "${line}")
  STRING(APPEND services_list "  ${name},\n")
ENDFOREACH()
FILE(WRITE ${CMAKE_CURRENT_BINARY_DIR}/fmp_services.h.tmp
     "/* From sql/sql_plugin_services.inl, by extra/mariadbfmp/CMakeLists.txt */\n"
     "static const char *const fmp_server_services[]=\n{\n${services_list}};\n")
CONFIGURE_FILE(${CMAKE_CURRENT_BINARY_DIR}/fmp_services.h.tmp
               ${CMAKE_CURRENT_BINARY_DIR}/fmp_services.h COPYONLY)

SET(FMP_SOURCES fmp_main.cc fmp_leader.cc fmp_listen.cc fmp_options.cc
    fmp_plugin.cc fmp_context.cc)
# The client library in a routine, as in the server: see sql/psm_client.cc
IF(TARGET psm_client)
  LIST(APPEND FMP_SOURCES fmp_client.cc $<TARGET_OBJECTS:psm_client>)
ENDIF()

# Beside mariadbd, where the server looks for it, see psm_fence_init()
MYSQL_ADD_EXECUTABLE(mariadbfmp ${FMP_SOURCES}
  DESTINATION ${INSTALL_SBINDIR} COMPONENT Server)
TARGET_INCLUDE_DIRECTORIES(mariadbfmp PRIVATE
  ${CMAKE_SOURCE_DIR}/sql ${CMAKE_CURRENT_BINARY_DIR})
TARGET_LINK_LIBRARIES(mariadbfmp psm_fence_protocol vio mysys strings
  ${CMAKE_DL_LIBS} ${CMAKE_THREAD_LIBS_INIT})
ADD_DEPENDENCIES(mariadbfmp GenError)
# With setproctitle(), of the C library (the BSDs) or of libbsd, the
# processes' command lines say what they are, as their names do
# (fmp_set_title()); without it, only their names do
INCLUDE(CheckSymbolExists)
CHECK_SYMBOL_EXISTS(setproctitle "unistd.h" HAVE_SETPROCTITLE)
IF(HAVE_SETPROCTITLE)
  TARGET_COMPILE_DEFINITIONS(mariadbfmp PRIVATE HAVE_SETPROCTITLE)
ELSE()
  SET(CMAKE_REQUIRED_LIBRARIES bsd)
  CHECK_SYMBOL_EXISTS(setproctitle "bsd/unistd.h" HAVE_BSD_SETPROCTITLE)
  UNSET(CMAKE_REQUIRED_LIBRARIES)
ENDIF()
CHECK_SYMBOL_EXISTS(closefrom "unistd.h" HAVE_CLOSEFROM)
IF(HAVE_CLOSEFROM)
  TARGET_COMPILE_DEFINITIONS(mariadbfmp PRIVATE HAVE_CLOSEFROM)
ENDIF()
IF(HAVE_BSD_SETPROCTITLE)
  TARGET_COMPILE_DEFINITIONS(mariadbfmp PRIVATE HAVE_BSD_SETPROCTITLE)
  TARGET_LINK_LIBRARIES(mariadbfmp bsd)
ENDIF()
# Plugins find mysql_real_connect() and the rest in the program, as in the
# server
SET_TARGET_PROPERTIES(mariadbfmp PROPERTIES ENABLE_EXPORTS TRUE)

IF(WITH_UNIT_TESTS AND TARGET psm_example AND TARGET mytap)
  ADD_EXECUTABLE(psm_fence-t ${CMAKE_SOURCE_DIR}/unittest/sql/psm_fence-t.cc)
  TARGET_INCLUDE_DIRECTORIES(psm_fence-t PRIVATE
    ${CMAKE_SOURCE_DIR}/sql ${CMAKE_SOURCE_DIR}/unittest/mytap)
  TARGET_LINK_LIBRARIES(psm_fence-t psm_fence_protocol vio mysys mytap)
  ADD_DEPENDENCIES(psm_fence-t GenError mariadbfmp psm_example)
  TARGET_COMPILE_DEFINITIONS(psm_fence-t PRIVATE
    FMP_PROGRAM="$<TARGET_FILE:mariadbfmp>"
    FMP_PLUGIN_LIBRARY="$<TARGET_FILE:psm_example>"
    FMP_MESSAGES="${CMAKE_BINARY_DIR}/sql/share")
  MY_ADD_TEST(psm_fence)
ENDIF()

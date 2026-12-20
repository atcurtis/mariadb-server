# Copyright (c) 2012, Antony T Curtis. All rights reserved.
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
# Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301 USA

MYSQL_ADD_PLUGIN(psm_example psm_example.c
  MODULE_ONLY MODULE_OUTPUT_NAME "psm_example" COMPONENT Test)

# The routines of this one only need the client library
IF(UNIX AND TARGET libmariadb)
  MYSQL_ADD_PLUGIN(psm_client_example psm_client_example.c
    MODULE_ONLY MODULE_OUTPUT_NAME "psm_client_example" COMPONENT Test)
  IF(TARGET psm_client_example)
    TARGET_INCLUDE_DIRECTORIES(psm_client_example BEFORE PRIVATE
      ${CMAKE_BINARY_DIR}/libmariadb/include
      ${CMAKE_SOURCE_DIR}/libmariadb/include)
    TARGET_LINK_LIBRARIES(psm_client_example libmariadb ${CMAKE_DL_LIBS})
    # The client library can not be loaded a second time without a leak
    IF(CMAKE_SYSTEM_NAME MATCHES "Linux|FreeBSD|SunOS")
      SET_PROPERTY(TARGET psm_client_example APPEND_STRING PROPERTY
                   LINK_FLAGS " -Wl,-z,nodelete")
    ENDIF()
    ADD_LIBRARY(psm_other_client MODULE psm_other_client.c)
    SET_TARGET_PROPERTIES(psm_other_client PROPERTIES PREFIX "")
    ADD_DEPENDENCIES(psm_client_example psm_other_client)
    INSTALL(TARGETS psm_other_client DESTINATION ${INSTALL_PLUGINDIR}
            COMPONENT Test)
  ENDIF()
ENDIF()

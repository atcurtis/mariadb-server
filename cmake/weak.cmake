# Copyright (c) 2012 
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
# Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA 

MACRO (MYSQL_CHECK_C_WEAK_SUPPORT)
  MESSAGE(STATUS "Checking for weak function attribute support")
  TRY_COMPILE(CHECK_WEAK_1 ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/cmake/weak.c
              COMPILE_DEFINITIONS -DCHECK_WEAK_ATTRIBUTE
              OUTPUT_VARIABLE OUTPUT)
  IF(CHECK_WEAK_1)
    SET(HAVE_CC_WEAK_ATTRIBUTE weak)
    ADD_DEFINITIONS(-DHAVE_CC_WEAK_ATTRIBUTE=weak)
  ELSE(CHECK_WEAK_1)
    TRY_COMPILE(CHECK_WEAK_2 ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/cmake/weak.c
                COMPILE_DEFINITIONS -DCHECK_WEAK_PRAGMA
                OUTPUT_VARIABLE OUTPUT)
    IF(CHECK_WEAK_2)
      SET(HAVE_CC_WEAK_PRAGMA 1)
      ADD_DEFINITIONS(-DHAVE_CC_WEAK_PRAGMA=1)
    ELSE(CHECK_WEAK_2)
      TRY_COMPILE(CHECK_WEAK_3 ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/cmake/weak.c
                  COMPILE_DEFINITIONS -DCHECK_WEAK_IMPORT
                  OUTPUT_VARIABLE OUTPUT)
      IF(CHECK_WEAK_3)
        SET(HAVE_CC_WEAK_ATTRIBUTE weak_import)
        ADD_DEFINITIONS(-DHAVE_CC_WEAK_ATTRIBUTE=weak_import)
        #LIB_EXTRA_LDFLAGS="[$]LIB_EXTRA_LDFLAGS -undefined dynamic_lookup"
      ENDIF(CHECK_WEAK_3)
    ENDIF(CHECK_WEAK_2)
  ENDIF(CHECK_WEAK_1)
ENDMACRO()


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


FIND_PACKAGE(Perl)
IF(PERL_FOUND)
  FIND_PACKAGE(PerlLibs)

  IF(PERLLIBS_FOUND)
    ADD_CUSTOM_COMMAND(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/perl_udf.cc
                       COMMAND ${PERL_EXECUTABLE} ARGS ${CMAKE_CURRENT_SOURCE_DIR}/doxsubpp.pl ${PERL_EXECUTABLE} perl_udf.xs ${CMAKE_CURRENT_BINARY_DIR}/perl_udf.cc
                       DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/perl_udf.xs
                       WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )

    ADD_CUSTOM_COMMAND(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/perlxsi.cc
                       COMMAND ${PERL_EXECUTABLE} ARGS -MExtUtils::Embed -e xsinit -- -std -o ${CMAKE_CURRENT_BINARY_DIR}/perlxsi.cc MySQLUDF
                       DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/MySQLUDF.pm
                       WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )

    INCLUDE_DIRECTORIES(${PERL_INCLUDE_PATH})
    SET(DEFAULT_MODULE_PATH ${PLUGINDIR}/perl)
    ADD_DEFINITIONS(-DDEFAULT_MODULE_PATH="${DEFAULT_MODULE_PATH}")
    SET(CMAKE_CXX_FLAGS -g ${PERL_CXX_FLAGS})
    SET(PSMPERL_SOURCES perlxsi.cc perl_init.cc ${CMAKE_CURRENT_BINARY_DIR}/perl_udf.cc)

    MYSQL_ADD_PLUGIN(psm_perl ${PSMPERL_SOURCES}
      LINK_LIBRARIES ${PERL_LIBRARY}
      MODULE_ONLY MODULE_OUTPUT_NAME "psm_perl")

  ENDIF(PERLLIBS_FOUND)
ENDIF(PERL_FOUND)


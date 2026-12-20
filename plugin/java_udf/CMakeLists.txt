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

FIND_PACKAGE(Java 11 COMPONENTS Development)
FIND_PACKAGE(JNI)

IF(NOT Java_Development_FOUND OR NOT JAVA_INCLUDE_PATH OR NOT JAVA_JVM_LIBRARY
   OR WIN32)
  IF(PLUGIN_PSM_JAVA STREQUAL "YES")
    MESSAGE(FATAL_ERROR "psm_java needs a Java development kit, 11 or later")
  ENDIF()
  RETURN()
ENDIF()

INCLUDE(UseJava)
SET(CMAKE_JAVA_COMPILE_FLAGS --release 11 -encoding UTF-8)

# The virtual machine is loaded when the plugin is, and not linked, as its path
# has the version of Java in it
INCLUDE_DIRECTORIES(${JAVA_INCLUDE_PATH} ${JAVA_INCLUDE_PATH2})
SET(PSMJAVA_DIR ${INSTALL_PLUGINDIRABS}/java)
ADD_DEFINITIONS(-DDEFAULT_JVM_OPTIONS_FILE="${PSMJAVA_DIR}/jvm_options.cnf"
                -DDEFAULT_JAVA_LIBRARY="${JAVA_JVM_LIBRARY}")

MYSQL_ADD_PLUGIN(psm_java java_udf.cc jnicallback.cc native_jvm.cc
  LINK_LIBRARIES ${CMAKE_DL_LIBS}
  MODULE_ONLY MODULE_OUTPUT_NAME "psm_java" COMPONENT java-psm)

IF(NOT TARGET psm_java)
  RETURN()
ENDIF()

# The virtual machine can not be ended, and it has pointers into the plugin
IF(CMAKE_SYSTEM_NAME MATCHES "Linux|FreeBSD|SunOS")
  SET_PROPERTY(TARGET psm_java APPEND_STRING PROPERTY
               LINK_FLAGS " -Wl,-z,nodelete")
ENDIF()

FILE(GLOB PSMJAVA_UDF_SOURCES com/mysql/udf/*.java com/mysql/udf/util/*.java)
FILE(GLOB PSMJAVA_EXAMPLE_SOURCES org/example/mysql/udf/*.java)

ADD_JAR(java_udf ${PSMJAVA_UDF_SOURCES})
ADD_JAR(java_udf_example SOURCES ${PSMJAVA_EXAMPLE_SOURCES}
        INCLUDE_JARS java_udf)
ADD_DEPENDENCIES(psm_java java_udf java_udf_example)

CONFIGURE_FILE(jvm_options.cnf.in jvm_options.cnf @ONLY)
CONFIGURE_FILE(jvm_options_test.cnf.in jvm_options_test.cnf @ONLY)

GET_TARGET_PROPERTY(PSMJAVA_JAR java_udf JAR_FILE)
INSTALL(FILES ${PSMJAVA_JAR} ${CMAKE_CURRENT_BINARY_DIR}/jvm_options.cnf
        DESTINATION ${INSTALL_PLUGINDIR}/java COMPONENT java-psm)

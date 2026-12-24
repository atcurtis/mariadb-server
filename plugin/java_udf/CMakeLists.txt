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

FIND_PACKAGE(Java)
FIND_PACKAGE(JNI)

# Not Java_VERSION, which cmake/FindJava.cmake sets only the first time
IF(Java_JAVAC_EXECUTABLE AND Java_JAR_EXECUTABLE)
  EXECUTE_PROCESS(COMMAND ${Java_JAVAC_EXECUTABLE} --release 11 -version
                  RESULT_VARIABLE PSMJAVA_JAVAC_RESULT
                  OUTPUT_QUIET ERROR_QUIET)
ENDIF()

IF(NOT "${PSMJAVA_JAVAC_RESULT}" STREQUAL "0" OR WIN32 OR
   NOT JAVA_INCLUDE_PATH OR NOT JAVA_JVM_LIBRARY)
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
# The options are the user's to change, so where a layout has a directory for
# configuration, they are there, kept by an upgrade. Not named *.cnf, which
# the server would read as its own options from that directory.
IF(INSTALL_SYSCONF2DIR)
  SET(PSMJAVA_OPTIONS_DIR ${INSTALL_SYSCONF2DIR})
  IF(NOT IS_ABSOLUTE "${PSMJAVA_OPTIONS_DIR}")
    SET(PSMJAVA_OPTIONS_DIR "${CMAKE_INSTALL_PREFIX}/${PSMJAVA_OPTIONS_DIR}")
  ENDIF()
  SET(PSMJAVA_OPTIONS_FILE psm_java.options)
ELSE()
  SET(PSMJAVA_OPTIONS_DIR ${PSMJAVA_DIR})
  SET(PSMJAVA_OPTIONS_FILE jvm_options.cnf)
ENDIF()
ADD_DEFINITIONS(
  -DDEFAULT_JVM_OPTIONS_FILE="${PSMJAVA_OPTIONS_DIR}/${PSMJAVA_OPTIONS_FILE}"
  -DDEFAULT_JAVA_LIBRARY="${JAVA_JVM_LIBRARY}")

MYSQL_ADD_PLUGIN(psm_java java_udf.cc java_call.cc jnicallback.cc native_jvm.cc
  jdbc_natives.cc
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

FILE(GLOB PSMJAVA_UDF_SOURCES com/mysql/udf/*.java com/mysql/udf/util/*.java
     org/mariadb/psm/jdbc/*.java org/mariadb/psm/library/*.java)
FILE(GLOB PSMJAVA_EXAMPLE_SOURCES org/example/mysql/udf/*.java)

# The service file registers jdbc:default:connection's driver for DriverManager
ADD_JAR(java_udf ${PSMJAVA_UDF_SOURCES} META-INF/services/java.sql.Driver)
ADD_JAR(java_udf_example SOURCES ${PSMJAVA_EXAMPLE_SOURCES}
        INCLUDE_JARS java_udf)
FILE(GLOB PSMJAVA_TEST_SOURCES
     ${CMAKE_SOURCE_DIR}/mysql-test/suite/psm/java/*.java)
ADD_JAR(java_udf_test SOURCES ${PSMJAVA_TEST_SOURCES}
        INCLUDE_JARS java_udf)
# Libraries for the tests: jars on no class path, which CREATE LIBRARY names
SET(PSMJAVA_LIB_DIR ${CMAKE_SOURCE_DIR}/mysql-test/suite/psm/java/lib)
ADD_JAR(psm_lib_b SOURCES ${PSMJAVA_LIB_DIR}/b/PsmLibB.java)
ADD_JAR(psm_lib_a SOURCES ${PSMJAVA_LIB_DIR}/a/PsmLibA.java
        INCLUDE_JARS psm_lib_b MANIFEST ${PSMJAVA_LIB_DIR}/a.mf)
ADD_JAR(psm_lib_c SOURCES ${PSMJAVA_LIB_DIR}/c/PsmLibA.java)
ADD_JAR(psm_lib_d SOURCES ${PSMJAVA_LIB_DIR}/d/PsmLibD.java
        INCLUDE_JARS psm_lib_b MANIFEST ${PSMJAVA_LIB_DIR}/d.mf)
ADD_DEPENDENCIES(psm_java java_udf java_udf_example java_udf_test
                 psm_lib_a psm_lib_b psm_lib_c psm_lib_d)

# The unit tests need JUnit 4
IF(WITH_UNIT_TESTS)
  FIND_JAR(PSMJAVA_JUNIT_JAR NAMES junit4)
  FIND_JAR(PSMJAVA_HAMCREST_JAR NAMES hamcrest-core hamcrest-all hamcrest)
  MARK_AS_ADVANCED(PSMJAVA_JUNIT_JAR PSMJAVA_HAMCREST_JAR)
  IF(PSMJAVA_JUNIT_JAR AND PSMJAVA_HAMCREST_JAR)
    FILE(GLOB_RECURSE PSMJAVA_UNIT_SOURCES com/mysql/udf/test/*.java
         org/mariadb/psm/jdbc/test/*.java org/mariadb/psm/library/test/*.java)
    ADD_JAR(java_udf_unit SOURCES ${PSMJAVA_UNIT_SOURCES}
            INCLUDE_JARS java_udf java_udf_example ${PSMJAVA_JUNIT_JAR})
    ADD_DEPENDENCIES(psm_java java_udf_unit)
    FILE(GLOB_RECURSE PSMJAVA_UNIT_CLASSES
         RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} com/mysql/udf/test/*Test.java
         org/mariadb/psm/jdbc/test/*Test.java
         org/mariadb/psm/library/test/*Test.java)
    STRING(REPLACE ".java" "" PSMJAVA_UNIT_CLASSES "${PSMJAVA_UNIT_CLASSES}")
    STRING(REPLACE "/" "." PSMJAVA_UNIT_CLASSES "${PSMJAVA_UNIT_CLASSES}")
    SET(PSMJAVA_UNIT_PATH java_udf.jar java_udf_example.jar java_udf_unit.jar
        ${PSMJAVA_JUNIT_JAR} ${PSMJAVA_HAMCREST_JAR})
    STRING(REPLACE ";" ":" PSMJAVA_UNIT_PATH "${PSMJAVA_UNIT_PATH}")
    ADD_TEST(NAME java_udf
             COMMAND ${Java_JAVA_EXECUTABLE} -cp ${PSMJAVA_UNIT_PATH}
                     org.junit.runner.JUnitCore ${PSMJAVA_UNIT_CLASSES}
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  ENDIF()
ENDIF()

# MariaDB Connector/J as the distribution packages it, for jdbc:default:connection
FIND_JAR(PSMJAVA_CONNECTORJ_JAR NAMES mariadb-java-client)
MARK_AS_ADVANCED(PSMJAVA_CONNECTORJ_JAR)
IF(PSMJAVA_CONNECTORJ_JAR)
  SET(PSMJAVA_CONNECTORJ_PATH ":${PSMJAVA_CONNECTORJ_JAR}")
ELSE()
  SET(PSMJAVA_CONNECTORJ_PATH "")
ENDIF()

# Pom libraries, on the distribution's Maven Resolver, found jar by jar by
# the names all the distributions give them. Without all of them
# java_udf_maven.jar is not built, and pom libraries are refused.
SET(PSMJAVA_MAVEN_JARS
    maven-resolver-api maven-resolver-spi maven-resolver-impl
    maven-resolver-util maven-resolver-connector-basic
    maven-resolver-transport-file maven-resolver-transport-wagon
    maven-resolver-provider-3.x maven-model-3.x maven-model-builder-3.x
    maven-builder-support-3.x maven-artifact-3.x maven-repository-metadata-3.x
    plexus-utils plexus-interpolation atinject-jsr330-api
    wagon-provider-api wagon-http wagon-http-shared
    httpclient httpcore commons-codec jcl-over-slf4j slf4j-api slf4j-nop)
# Those which only some resolver versions use
SET(PSMJAVA_MAVEN_OPTIONAL_JARS maven-resolver-named-locks commons-lang3 jsoup)
SET(PSMJAVA_MAVEN_CLASSPATH)
SET(PSMJAVA_MAVEN_MISSING)
FOREACH(name ${PSMJAVA_MAVEN_JARS} ${PSMJAVA_MAVEN_OPTIONAL_JARS})
  STRING(MAKE_C_IDENTIFIER "PSMJAVA_JAR_${name}" var)
  FIND_JAR(${var} NAMES ${name})
  MARK_AS_ADVANCED(${var})
  LIST(FIND PSMJAVA_MAVEN_OPTIONAL_JARS ${name} optional)
  IF(${var})
    LIST(APPEND PSMJAVA_MAVEN_CLASSPATH ${${var}})
  ELSEIF(optional EQUAL -1)
    LIST(APPEND PSMJAVA_MAVEN_MISSING ${name})
  ENDIF()
ENDFOREACH()
IF(PSMJAVA_MAVEN_MISSING)
  MESSAGE(STATUS "Java pom libraries are not built, as there is no "
          "${PSMJAVA_MAVEN_MISSING}")
ELSE()
  FILE(GLOB PSMJAVA_MAVEN_SOURCES maven/org/mariadb/psm/maven/*.java)
  ADD_JAR(java_udf_maven SOURCES ${PSMJAVA_MAVEN_SOURCES}
          INCLUDE_JARS java_udf ${PSMJAVA_MAVEN_CLASSPATH})
  ADD_DEPENDENCIES(psm_java java_udf_maven)
  # The packaged jars, which java_udf.jar loads the resolver with
  STRING(REPLACE ";" "\n" PSMJAVA_MAVEN_LINES "${PSMJAVA_MAVEN_CLASSPATH}")
  FILE(WRITE ${CMAKE_CURRENT_BINARY_DIR}/java_udf_maven.classpath
       "${PSMJAVA_MAVEN_LINES}\n")
  GET_TARGET_PROPERTY(PSMJAVA_MAVEN_JAR java_udf_maven JAR_FILE)
  INSTALL(FILES ${PSMJAVA_MAVEN_JAR}
                ${CMAKE_CURRENT_BINARY_DIR}/java_udf_maven.classpath
          DESTINATION ${INSTALL_PLUGINDIR}/java COMPONENT java-psm)
ENDIF()

CONFIGURE_FILE(jvm_options.cnf.in jvm_options.cnf @ONLY)

# For the tests, where the jars were built and where they are installed
SET(PSMJAVA_JAR_DIR ${CMAKE_CURRENT_BINARY_DIR})
SET(PSMJAVA_TEST_JAR_DIR ${CMAKE_CURRENT_BINARY_DIR})
CONFIGURE_FILE(jvm_options_test.cnf.in jvm_options_test.cnf @ONLY)
# The same without Connector/J, for the test of its absence
SET(PSMJAVA_CONNECTORJ_SAVED "${PSMJAVA_CONNECTORJ_PATH}")
SET(PSMJAVA_CONNECTORJ_PATH "")
CONFIGURE_FILE(jvm_options_test.cnf.in jvm_options_test_no_connectorj.cnf @ONLY)
SET(PSMJAVA_CONNECTORJ_PATH "${PSMJAVA_CONNECTORJ_SAVED}")
# And with the Maven Resolver hidden, for the test of its absence
FILE(READ ${CMAKE_CURRENT_BINARY_DIR}/jvm_options_test.cnf PSMJAVA_OPTIONS)
FILE(WRITE ${CMAKE_CURRENT_BINARY_DIR}/jvm_options_test_no_maven.cnf
     "${PSMJAVA_OPTIONS}-Dpsm.java.maven=off\n")
IF(INSTALL_MYSQLTESTDIR)
  SET(PSMJAVA_JAR_DIR ${PSMJAVA_DIR})
  SET(PSMJAVA_TEST_JAR_DIR
      ${CMAKE_INSTALL_PREFIX}/${INSTALL_MYSQLTESTDIR}/suite/psm/java)
  CONFIGURE_FILE(jvm_options_test.cnf.in
                 install/jvm_options_test.cnf @ONLY)
  SET(PSMJAVA_CONNECTORJ_PATH "")
  CONFIGURE_FILE(jvm_options_test.cnf.in
                 install/jvm_options_test_no_connectorj.cnf @ONLY)
  SET(PSMJAVA_CONNECTORJ_PATH "${PSMJAVA_CONNECTORJ_SAVED}")
  FILE(READ ${CMAKE_CURRENT_BINARY_DIR}/install/jvm_options_test.cnf
       PSMJAVA_OPTIONS)
  FILE(WRITE ${CMAKE_CURRENT_BINARY_DIR}/install/jvm_options_test_no_maven.cnf
       "${PSMJAVA_OPTIONS}-Dpsm.java.maven=off\n")
  GET_TARGET_PROPERTY(PSMJAVA_EXAMPLE_JAR java_udf_example JAR_FILE)
  GET_TARGET_PROPERTY(PSMJAVA_TEST_JAR java_udf_test JAR_FILE)
  SET(PSMJAVA_LIB_JARS)
  FOREACH(lib psm_lib_a psm_lib_b psm_lib_c psm_lib_d)
    GET_TARGET_PROPERTY(jar ${lib} JAR_FILE)
    LIST(APPEND PSMJAVA_LIB_JARS ${jar})
  ENDFOREACH()
  INSTALL(FILES ${PSMJAVA_EXAMPLE_JAR} ${PSMJAVA_TEST_JAR} ${PSMJAVA_LIB_JARS}
                ${CMAKE_CURRENT_BINARY_DIR}/install/jvm_options_test.cnf
                ${CMAKE_CURRENT_BINARY_DIR}/install/jvm_options_test_no_connectorj.cnf
                ${CMAKE_CURRENT_BINARY_DIR}/install/jvm_options_test_no_maven.cnf
          DESTINATION ${INSTALL_MYSQLTESTDIR}/suite/psm/java COMPONENT Test)
ENDIF()

GET_TARGET_PROPERTY(PSMJAVA_JAR java_udf JAR_FILE)
INSTALL(FILES ${PSMJAVA_JAR} DESTINATION ${INSTALL_PLUGINDIR}/java
        COMPONENT java-psm)
INSTALL(FILES ${CMAKE_CURRENT_BINARY_DIR}/jvm_options.cnf
        DESTINATION ${PSMJAVA_OPTIONS_DIR} RENAME ${PSMJAVA_OPTIONS_FILE}
        COMPONENT java-psm)

RETURN()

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


FIND_PACKAGE(Java COMPONENTS Development)
FIND_PACKAGE(JNI)
FIND_PACKAGE(Perl)
IF(Java_Development_FOUND AND JNI_FOUND AND PERL_FOUND)

  INCLUDE(UseJava)

  SET(CMAKE_JAVA_INCLUDE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/mysql-connector-java-6.0-nightly-bin.jar)

  FIND_PROGRAM(Java_JAVAH_EXECUTABLE
    NAMES javah
    HINTS ${_JAVA_HINTS}
    PATHS ${_JAVA_PATHS}
  )

  ADD_CUSTOM_COMMAND(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/jnicallback.h
                     COMMAND ${Java_JAVAH_EXECUTABLE} ARGS ${CLASSPATH} -jni -o ${CMAKE_CURRENT_BINARY_DIR}/jnicallback.h com.mysql.udf.NativeUDFCallback
                     DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/com/mysql/udf/NativeUDFCallback.class
                     WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
  )
  ADD_CUSTOM_COMMAND(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/jnilinkage.h
                     COMMAND ${PERL_EXECUTABLE} ARGS ${CMAKE_CURRENT_SOURCE_DIR}/grokjni.pl ${CMAKE_CURRENT_BINARY_DIR}/jnicallback.h ${CMAKE_CURRENT_BINARY_DIR}/jnilinkage.h
                     DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/jnicallback.h
                     WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
  )


  INCLUDE_DIRECTORIES(${JNI_INCLUDE_DIRS})
  SET(DEFAULT_JVM_OPTIONS_FILE ${PLUGINDIR}/java/jvm_options.cnf)
  ADD_DEFINITIONS(-DDEFAULT_JVM_OPTIONS_FILE="${DEFAULT_JVM_OPTIONS_FILE}")
  SET(PSMJAVA_SOURCES java_udf.cc java_context.cc jbyte_array.cc
                      native_jvm.cc java_object_parameter.cc
                      jobject_wrapper.cc jvm_interface.cc
                      java_util_arraylist.cc jvm_singleton.cc jnicallback.cc
                      jniutils.cc
  )

  SET(PSMJAVA_EXAMPLE_SOURCES
        org/example/mysql/udf/Primes.java
        org/example/mysql/udf/PigLatin.java
        org/example/mysql/udf/Reverse.java
  )

  SET(PSMJAVA_UTIL_SOURCES
        com/mysql/udf/util/ThrowingResultSet.java
        com/mysql/udf/util/ThrowingResultSetMetaData.java
        com/mysql/udf/util/SimpleResultSet.java
        com/mysql/udf/util/Misc.java
        com/mysql/udf/util/NotImplementedException.java
  )

  SET(PSMJAVA_UDF_SOURCES
        com/mysql/udf/NativeRow.java
        com/mysql/udf/NativeRowData.java
        com/mysql/udf/MysqlIOtype2.java
        com/mysql/udf/InternalType.java
        com/mysql/udf/FunctionDescriptor.java
        com/mysql/udf/Invoker.java
        com/mysql/udf/ParameterClassFinder.java
        com/mysql/udf/UDFException.java
        com/mysql/udf/NativeUDFCallback.java
        com/mysql/udf/DataMarshal.java
        com/mysql/udf/UDFCallback.java
        com/mysql/udf/Context.java
        com/mysql/udf/ParsedFunction.java
        com/mysql/udf/UDFModule.java
        com/mysql/udf/LifeCycle.java
  )

  ADD_JAR(java_udf ${PSMJAVA_UDF_SOURCES})
  ADD_JAR(java_udf_util ${PSMJAVA_UTIL_SOURCES})
  ADD_JAR(java_udf_example ${PSMJAVA_EXAMPLE_SOURCES})

  CONFIGURE_FILE(${CMAKE_CURRENT_SOURCE_DIR}/jvm_options.cnf.in
                 ${CMAKE_CURRENT_BINARY_DIR}/jvm_options.cnf)
  CONFIGURE_FILE(${CMAKE_CURRENT_SOURCE_DIR}/jvm_options_test.cnf.in
                 ${CMAKE_CURRENT_BINARY_DIR}/jvm_options_test.cnf)

  MYSQL_ADD_PLUGIN(psm_java ${PSMJAVA_SOURCES}
    LINK_LIBRARIES ${JAVA_JVM_LIBRARY}
    DEPENDENCIES java_udf java_udf_util java_udf_example
    MODULE_ONLY MODULE_OUTPUT_NAME "psm_java")

ENDIF(Java_Development_FOUND AND JNI_FOUND AND PERL_FOUND)


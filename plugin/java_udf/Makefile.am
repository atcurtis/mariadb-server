# Copyright (C) 2007 MySQL AB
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

#called from the top level Makefile

SUBDIRS =		com org

MYSQLDATAdir =          $(localstatedir)
MYSQLSHAREdir =         $(pkgdatadir)
MYSQLBASEdir=           $(prefix)
MYSQLLIBdir=            $(pkglibdir)
pkgplugindir=           $(pkglibdir)/plugin
pkgjavadir=		$(pkgplugindir)/java
INCLUDES =              -I$(top_srcdir)/include -I$(top_builddir)/include \
			-I$(top_srcdir)/regex \
			-I$(top_srcdir)/sql \
                        -I$(srcdir)
JAVAROOT =		$(builddir)
WRAPLIBS=

SOURCEPATH =		-sourcepath $(srcdir)
CLASSPATH =		-classpath .:$(builddir):$(srcdir)/mysql-connector-java-6.0-nightly-bin.jar
JAR=			$(JAVA_BIN)/jar

LDADD =

DEFS =                  @DEFS@
DEFAULTS=		-DDEFAULT_JVM_OPTIONS_FILE="\"$(pkglibdir)/java/jvm_options.cnf\""

#noinst_PROGRAMS =       jbyte_array_test jvm_singleton_test native_jvm_test \
#                        java_context_test
pkgjava_DATA =		jvm_options.cnf \
			java_udf.jar java_udf_util.jar java_udf_example.jar
noinst_DATA =		jvm_options_test.cnf
noinst_HEADERS =	java_context.h jbyte_array.h jvm_singleton.h \
			java_object_parameter.h jobject_wrapper.h \
			native_jvm.h java_util_arraylist.h \
			jnilinkage.h jnicallback.h jniutils.h \
			jvm_interface.h test_utils.h

java_udf_source=	java_udf.cc java_context.cc jbyte_array.cc \
			native_jvm.cc java_object_parameter.cc \
			jobject_wrapper.cc jvm_interface.cc \
			java_util_arraylist.cc jvm_singleton.cc jnicallback.cc \
			jniutils.cc

EXTRA_LTLIBRARIES=	psm_java.la
pkgplugin_LTLIBRARIES=	@plugin_java_udf_shared_target@
psm_java_la_LDFLAGS=	-module -rpath $(pkgplugindir) $(JAVA_LDFLAGS)
psm_java_la_CXXFLAGS=	$(AM_CXXFLAGS) $(JAVA_CXXFLAGS) $(DEFAULTS) -DMYSQL_DYNAMIC_PLUGIN
psm_java_la_CFLAGS=	$(AM_CFLAGS) $(JAVA_CXXFLAGS) $(DEFAULTS) -DMYSQL_DYNAMIC_PLUGIN
psm_java_la_SOURCES=	$(java_udf_source)


java_udf_example_jar_sources=	\
	org/example/mysql/udf/Primes.java \
	org/example/mysql/udf/PigLatin.java \
	org/example/mysql/udf/Reverse.java

java_udf_util_jar_sources=	\
	com/mysql/udf/util/ThrowingResultSet.java \
	com/mysql/udf/util/ThrowingResultSetMetaData.java \
	com/mysql/udf/util/SimpleResultSet.java \
	com/mysql/udf/util/Misc.java \
	com/mysql/udf/util/NotImplementedException.java

java_udf_jar_sources=	\
	com/mysql/udf/NativeRow.java \
	com/mysql/udf/NativeRowData.java \
	com/mysql/udf/MysqlIOtype2.java \
	com/mysql/udf/InternalType.java \
	com/mysql/udf/FunctionDescriptor.java \
	com/mysql/udf/Invoker.java \
	com/mysql/udf/ParameterClassFinder.java \
	com/mysql/udf/UDFException.java \
	com/mysql/udf/NativeUDFCallback.java \
	com/mysql/udf/DataMarshal.java \
	com/mysql/udf/UDFCallback.java \
	com/mysql/udf/Context.java \
	com/mysql/udf/ParsedFunction.java \
	com/mysql/udf/UDFModule.java \
	com/mysql/udf/LifeCycle.java

noinst_JAVA=	\
	$(udf_java_jar_sources) $(udf_java_util_jar_sources) \
	$(udf_java_example_jar_sources)

java_udf_jar_classes= $(java_udf_jar_sources:.java=.class)
java_udf_util_jar_classes= $(java_udf_util_jar_sources:.java=.class)
java_udf_example_jar_classes= $(java_udf_example_jar_sources:.java=.class)


jnicallback.h: com/mysql/udf/NativeUDFCallback.class
	$(JAVAH) $(CLASSPATH) -jni -o $@ com.mysql.udf.NativeUDFCallback

.java.class:
	$(JAVAC) $(CLASSPATH) $(SOURCEPATH) -d $(builddir) $<

java_udf.jar: $(java_udf_jar_classes)
	$(JAR) cvf $@ com/mysql/udf/*.class

java_udf_util.jar: $(java_udf_util_jar_classes)
	$(JAR) cvf $@ com/mysql/udf/util/*.class

java_udf_example.jar: $(java_udf_example_jar_classes)
	$(JAR) cvf $@ org/example/mysql/udf/*.class

jnilinkage.h: jnicallback.h
	$(PERL) $(srcdir)/grokjni.pl < $< > $@

EXTRA_DIST =		plug.in jvm_options.cnf.in grokjni.pl \
			jvm_options_test.cnf.in \
			junit.jar mysql-connector-java-6.0-nightly-bin.jar
BUILT_SOURCES=		jnilinkage.h jnicallback.h \
			java_udf.jar java_udf_util.jar java_udf_example.jar


test:	jbyte_array_test jvm_singleton_test native_jvm_test java_context_test
	./jbyte_array_test
	./jvm_singleton_test 
	./native_jvm_test
	./java_context_test $(JVM_OPTIONS_FILE)
	$(JAVA) $(CLASSPATH) junit.textui.TestRunner com.mysql.udf.test.InvokerTest
	$(JAVA) $(CLASSPATH) junit.textui.TestRunner com.mysql.udf.test.UDFModuleTest
	$(JAVA) $(CLASSPATH) junit.textui.TestRunner com.mysql.udf.test.JniSimulationTest
	$(JAVA) $(CLASSPATH) junit.textui.TestRunner com.mysql.udf.test.FunctionDescriptorTest
	$(JAVA) $(CLASSPATH) junit.textui.TestRunner com.mysql.udf.test.ParameterClassFinderTest
	$(JAVA) $(CLASSPATH) junit.textui.TestRunner com.mysql.udf.test.ParsedFunctionTest
	$(JAVA) $(CLASSPATH) junit.textui.TestRunner com.mysql.udf.test.QuickAffirmationsTest

clean-local:
	-find $(builddir) -name '*.class' | xargs rm
	-rm -f $(BUILT_SOURCES)

# Don't update the files from bitkeeper
%::SCCS/s.%

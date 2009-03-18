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

if THREAD_SAFE_CLIENT
LIBMYSQLCLIENT_LA =             $(top_builddir)/libmysql_r/libmysqlclient_r.la
else
LIBMYSQLCLIENT_LA =             $(top_builddir)/libmysql/libmysqlclient.la
endif

MYSQLDATAdir =          $(localstatedir)
MYSQLSHAREdir =         $(pkgdatadir)
MYSQLBASEdir=           $(prefix)
MYSQLLIBdir=            $(pkglibdir)
pkgplugindir=           $(pkglibdir)/plugin
INCLUDES =              -I$(top_srcdir)/include -I$(top_builddir)/include \
			-I$(top_srcdir)/regex \
			-I$(top_srcdir)/sql \
                        -I$(srcdir)
WRAPLIBS=

LDADD =

DEFS =                  @DEFS@

noinst_HEADERS =	

EXTRA_LTLIBRARIES =	psm_example.la
pkgplugin_LTLIBRARIES =	@plugin_psmlang_example_shared_target@
psm_example_la_LDFLAGS =-module -rpath $(pkgplugindir)
psm_example_la_LIBADD = $(LDADD) $(LIBMYSQLCLIENT_LA)
psm_example_la_CXXFLAGS=$(AM_CFLAGS) -DMYSQL_DYNAMIC_PLUGIN
psm_example_la_CFLAGS =	$(AM_CFLAGS) -DMYSQL_DYNAMIC_PLUGIN
psm_example_la_SOURCES =psm_example.c


EXTRA_LIBRARIES =	libpsmexample.a
noinst_LIBRARIES =	@plugin_psmlang_example_static_target@
libpsmexample_a_CXXFLAGS =$(AM_CFLAGS)
libpsmexample_a_CFLAGS =$(AM_CFLAGS)
libpsmexample_a_SOURCES=psm_example.c


EXTRA_DIST =		plug.in
# Don't update the files from bitkeeper
%::SCCS/s.%

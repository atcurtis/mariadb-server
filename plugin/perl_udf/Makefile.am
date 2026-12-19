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

AUTOMAKE_OPTIONS= no-dependencies

pkglibdir=              $(libdir)/mysql
my_srcdir=              $(top_srcdir)/../..
my_builddir=            $(top_builddir)/../..
pkgplugindir=		$(pkglibdir)/plugin
pkgperldir=		$(pkgplugindir)/perl
INCLUDES =              -I$(my_srcdir)/include -I$(my_builddir)/include \
			-I$(my_srcdir)/regex \
			-I$(my_srcdir)/sql \
                        -I$(srcdir)

PERL_CFLAGS=    @PERL_CCOPTS@ -DDEFAULT_MODULE_PATH="\"$(pkglibdir)/perl\""
PERL_LDFLAGS=   @PERL_LDOPTS@
TYPEMAP=	-typemap @PERL_TYPEMAP@


WRAPLIBS=

LDADD =

DEFS =                  @DEFS@
noinst_HEADERS =	perl_init.h
BUILT_SOURCES =		perlxsi.cc perl_udf.cc
pkgperl_DATA =		MySQLUDF.pm

pkgplugin_LTLIBRARIES=	psm_perl.la
psm_perl_la_LDFLAGS=	-module -rpath $(pkgplugindir) $(PERL_LDFLAGS)
psm_perl_la_CXXFLAGS=	$(AM_CFLAGS) $(PERL_CFLAGS) -DMYSQL_DYNAMIC_PLUGIN
psm_perl_la_CFLAGS=	$(AM_CFLAGS) $(PERL_CFLAGS) -DMYSQL_DYNAMIC_PLUGIN
psm_perl_la_SOURCES=	perl_udf.cc perl_init.cc perlxsi.cc


perlxsi.cc:
	$(PERL) -MExtUtils::Embed -e xsinit -- -std -o $@ MySQLUDF

perl_udf.cc: typemap perl_udf.xs
	xsubpp -C++ -prototypes $(TYPEMAP) -typemap $+ >$@.tmp && \
	cp $@.tmp $@
	rm -f $@.tmp

clean-local:
	-rm $(BUILT_SOURCES)

EXTRA_DIST =		plug.in perl_udf.xs typemap \
			MySQLUDF.pm MyUDFExample.pm MyDBIExample.pm

# Don't update the files from bitkeeper
%::SCCS/s.%

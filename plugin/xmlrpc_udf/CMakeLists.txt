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

FIND_PACKAGE(XMLRPC COMPONENTS client)

IF(XMLRPC_FOUND)

  INCLUDE_DIRECTORIES(${XMLRPC_INCLUDE_DIRS})

  MYSQL_ADD_PLUGIN(psm_xmlrpc xmlrpc.c
    LINK_LIBRARIES ${XMLRPC_LIBRARIES}
    MODULE_ONLY MODULE_OUTPUT_NAME "psm_xmlrpc")

ENDIF(XMLRPC_FOUND)

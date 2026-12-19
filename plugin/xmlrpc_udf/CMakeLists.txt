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

# curl_multi_poll() is new in 7.66
FIND_PACKAGE(CURL 7.66)
FIND_PACKAGE(LibXml2)

IF(CURL_FOUND AND LIBXML2_FOUND)
  INCLUDE_DIRECTORIES(SYSTEM ${CURL_INCLUDE_DIRS} ${LIBXML2_INCLUDE_DIR})
  MYSQL_ADD_PLUGIN(psm_xmlrpc xmlrpc.c
    LINK_LIBRARIES ${CURL_LIBRARIES} ${LIBXML2_LIBRARIES}
    MODULE_ONLY MODULE_OUTPUT_NAME "psm_xmlrpc" COMPONENT xmlrpc-psm)
  # The libraries keep data for each thread, and can have threads of their own
  # to look up names. So they must stay when the plugin is uninstalled.
  IF(TARGET psm_xmlrpc AND CMAKE_SYSTEM_NAME MATCHES "Linux|FreeBSD|SunOS")
    SET_PROPERTY(TARGET psm_xmlrpc APPEND_STRING PROPERTY
                 LINK_FLAGS " -Wl,-z,nodelete")
  ENDIF()
ENDIF()

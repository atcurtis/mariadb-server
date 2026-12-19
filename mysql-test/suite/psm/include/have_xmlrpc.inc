#
# Install the XMLRPC language and start the server to call.
# Sets $url. The test ends with stop_xmlrpc.inc.
#
--source include/not_embedded.inc
--source include/not_windows.inc
if (!$PSM_XMLRPC_SO)
{
  --skip Needs the psm_xmlrpc plugin
}
--error 0,1,127
--exec python3 -c "import xmlrpc.client, http.server" > /dev/null 2>&1
if ($sys_errno)
{
  --skip Needs Python 3
}
--exec python3 $MYSQL_TEST_DIR/suite/psm/include/xmlrpc_server.py $MYSQLTEST_VARDIR/tmp/xmlrpc_port.inc
--source $MYSQLTEST_VARDIR/tmp/xmlrpc_port.inc
--remove_file $MYSQLTEST_VARDIR/tmp/xmlrpc_port.inc
let $url= xmlrpc://127.0.0.1:$xmlrpc_port/RPC2;
--disable_query_log
eval INSTALL PLUGIN XMLRPC SONAME '$PSM_XMLRPC_SO';
--enable_query_log

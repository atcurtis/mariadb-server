--disable_query_log
--disable_result_log
eval CREATE FUNCTION test.xmlrpc_stop() RETURNS INT NO SQL
  LANGUAGE XMLRPC EXTERNAL NAME '$url;test.shutdown';
--disable_ps2_protocol
SELECT test.xmlrpc_stop();
--enable_ps2_protocol
DROP FUNCTION test.xmlrpc_stop;
UNINSTALL PLUGIN XMLRPC;
--enable_result_log
--enable_query_log

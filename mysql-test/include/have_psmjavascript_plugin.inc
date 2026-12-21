# The test is skipped by suite.pm if the server has no psm_quickjs, the
# plugin of the JavaScript language
if (`SELECT COUNT(*) = 0 FROM information_schema.PLUGINS
     WHERE PLUGIN_NAME = 'QuickJS' AND PLUGIN_TYPE = 'PSM LANGUAGE' AND
           PLUGIN_STATUS = 'ACTIVE'`)
{
  --skip Needs the psm_quickjs plugin
}

# The console writes into the error log, at its levels
--disable_query_log
call mtr.add_suppression("JavaScript: [0-9]+");
--enable_query_log

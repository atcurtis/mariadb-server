# The test is skipped by suite.pm if the server has no psm_java
if (`SELECT COUNT(*) = 0 FROM information_schema.PLUGINS
     WHERE PLUGIN_NAME = 'Java' AND PLUGIN_TYPE = 'PSM LANGUAGE' AND
           PLUGIN_STATUS = 'ACTIVE'`)
{
  --skip Needs the psm_java plugin
}

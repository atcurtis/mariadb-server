# The test is skipped by suite.pm if the server has no psm_perl
if (`SELECT COUNT(*) = 0 FROM information_schema.PLUGINS
     WHERE PLUGIN_NAME = 'Perl' AND PLUGIN_TYPE = 'PSM LANGUAGE' AND
           PLUGIN_STATUS = 'ACTIVE'`)
{
  --skip Needs the psm_perl plugin
}

# The test is skipped by suite.pm if the server has no psm_wasm, the plugin
# of the Wasm language
if (`SELECT COUNT(*) = 0 FROM information_schema.PLUGINS
     WHERE PLUGIN_NAME = 'Wasm' AND PLUGIN_TYPE = 'PSM LANGUAGE' AND
           PLUGIN_STATUS = 'ACTIVE'`)
{
  --skip Needs the psm_wasm plugin
}
# Its routines only run fenced, so psm_fenced makes no difference to them
--source suite/psm/include/have_psm_fence.inc
--source suite/psm/include/not_fenced.inc

--source include/not_embedded.inc
if (!$PSM_EXAMPLE_SO)
{
  --skip Needs the psm_example plugin
}
--replace_regex /\.dll/.so/
eval INSTALL PLUGIN Deep_Thought SONAME '$PSM_EXAMPLE_SO';

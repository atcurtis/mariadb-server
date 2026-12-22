# Fenced routines: mariadbfmp, which is not on Windows
--source include/not_embedded.inc
if (!$PSM_FENCE)
{
  --skip Needs mariadbfmp
}

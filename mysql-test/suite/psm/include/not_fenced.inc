# The test can't run fenced: it reads what stays in the fence process,
# such as a plugin's status variables
if (`SELECT @@psm_fenced <> ''`)
{
  --skip Not with psm_fenced
}

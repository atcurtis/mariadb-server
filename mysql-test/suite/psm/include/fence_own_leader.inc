# The test is of the leader which the server starts, or of what it says in the
# server's error log: not for a run with --mysqld=--psm-fence-socket
if (`SELECT @@psm_fence_socket <> ''`)
{
  --skip Needs the server's own fmp leader
}

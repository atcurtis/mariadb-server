# Six sessions call p() at once, each its own answers; the one numbered
# $crash_in crashes its process in the middle. A session lets its process
# go when it disconnects, right after its result.
#
# The first three have processes before the others call: they are reaped
# first, and their disconnects give the others theirs. A later one which
# had a process first would keep it until it was reaped, while one
# reaped before it waited.
let $n= 1;
while ($n <= 6)
{
  if ($n == 4)
  {
    connection default;
    let $wait_condition= SELECT VARIABLE_VALUE >= 3
      FROM information_schema.GLOBAL_STATUS
      WHERE VARIABLE_NAME = 'Psm_fence_processes';
    --source include/wait_condition.inc
  }
  connect (con$n,localhost,root);
  let $crash= `SELECT $n = $crash_in`;
  send_eval CALL p($crash);
  inc $n;
}
let $n= 1;
while ($n <= 6)
{
  connection con$n;
  reap;
  disconnect con$n;
  inc $n;
}
connection default;
--source include/wait_until_count_sessions.inc

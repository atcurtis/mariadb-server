# Six sessions call p() at once, each its own answers; the one numbered
# $crash_in crashes its process in the middle. A session lets its process
# go when it disconnects, right after its result.
let $n= 1;
while ($n <= 6)
{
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

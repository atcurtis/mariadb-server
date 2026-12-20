--echo #
--echo # Sessions run Perl at the same time
--echo #

CREATE FUNCTION meet(file TEXT, me INT, all_ INT) RETURNS TEXT
  LANGUAGE Perl NO SQL EXTERNAL NAME 'PsmTest::meet';
CREATE FUNCTION visits() RETURNS INT
  LANGUAGE Perl NO SQL EXTERNAL NAME 'PsmTest::visits';

--disable_query_log
let $i= 8;
while ($i)
{
  connect (con$i,localhost,root);
  dec $i;
}

--echo # First with new interpreters, then with the same ones again
let $round= 2;
while ($round)
{
  let $i= 8;
  while ($i)
  {
    connection con$i;
    send_eval SELECT meet('$MYSQLTEST_VARDIR/tmp/meet$round', $i, 8) AS a;
    dec $i;
  }
  let $i= 8;
  while ($i)
  {
    connection con$i;
    reap;
    dec $i;
  }
  --remove_files_wildcard $MYSQLTEST_VARDIR/tmp meet$round.*
  dec $round;
}
--enable_query_log

# The routines count their calls, and the ps2 protocol runs a SELECT twice
--disable_ps2_protocol
--echo # Package variables belong to one session
connection con1;
SELECT visits();
SELECT visits();
connection con2;
SELECT visits();
connection con1;
SELECT visits();
--echo # The next user of the connection gets a new interpreter
change_user root,,test;
SELECT visits();
--enable_ps2_protocol

connection default;
--disable_query_log
let $i= 8;
while ($i)
{
  disconnect con$i;
  dec $i;
}
--enable_query_log
DROP FUNCTION meet;
DROP FUNCTION visits;
--source include/wait_until_count_sessions.inc

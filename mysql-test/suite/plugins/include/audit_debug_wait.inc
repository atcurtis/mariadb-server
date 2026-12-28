# A session waits in a routine, and goes on or is killed
INSTALL SONAME 'audit_debug_test';
--delimiter //
CREATE PROCEDURE p1()
BEGIN
  DECLARE CONTINUE HANDLER FOR SQLEXCEPTION SET @r= 'handled';
  SET @r= 1;
  SET @r= 2;
  SET @r= 3;
END//
--delimiter ;

let $wait_condition= SELECT COUNT(*) = 1 FROM information_schema.processlist
  WHERE state = 'Paused by an audit plugin';

connect (con1,localhost,root,,test);
let $id= `SELECT CONNECTION_ID()`;
SET debug_dap_cookie= 'test', audit_debug_test_pause= 5;

--echo # Resume
--send CALL p1()
connection default;
--source include/wait_condition.inc
SET GLOBAL audit_debug_test_resume= 1;
connection con1;
--reap
SELECT @r;

--echo # KILL QUERY
--send CALL p1()
connection default;
--source include/wait_condition.inc
--disable_query_log
eval KILL QUERY $id;
--enable_query_log
connection con1;
--error ER_QUERY_INTERRUPTED
--reap
--echo # Line 5 was not executed, nor the handler
SELECT @r;

--echo # max_statement_time
SET max_statement_time= 0.5;
--error ER_STATEMENT_TIMEOUT
CALL p1();
SET max_statement_time= 0;
SELECT @r;

--echo # KILL CONNECTION
--send CALL p1()
connection default;
--source include/wait_condition.inc
--disable_query_log
eval KILL CONNECTION $id;
--enable_query_log
connection con1;
--error ER_CONNECTION_KILLED,2006,2013,2026
--reap
connection default;
let $wait_condition= SELECT COUNT(*) = 0 FROM information_schema.processlist
  WHERE id = $id;
--source include/wait_condition.inc
disconnect con1;
let $wait_condition= SELECT COUNT(*) = 1 FROM information_schema.processlist
  WHERE state = 'Paused by an audit plugin';

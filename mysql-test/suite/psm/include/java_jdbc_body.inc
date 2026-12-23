# The tests of java_jdbc.test, run fenced and in the server
SET @caller= CONNECTION_ID();
CREATE TABLE t1 (a INT) ENGINE=InnoDB;
CREATE FUNCTION j_same() RETURNS TEXT READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.same';
CREATE FUNCTION j_nosql() RETURNS TEXT NO SQL
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.same';
CREATE FUNCTION j_thread() RETURNS TEXT READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.otherThread';
CREATE FUNCTION j_options(u TEXT) RETURNS TEXT READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.withOptions';
CREATE PROCEDURE j_insert(v BIGINT) MODIFIES SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.insertProc';

--echo # The caller's session, its connection and database
SELECT j_same();

--echo # A NO SQL routine may not connect
--replace_regex /Java: .*(this routine may not run SQL).*/Java: ... \1/
--error ER_ERROR_WHEN_EXECUTING_COMMAND
SELECT j_nosql();

--echo # Nor may another thread of the routine
SELECT j_thread();

--echo # Connector/J's options, but not sessionVariables
--replace_regex /Java: [a-zA-Z.]*SQLException: /Java: SQLException: /
--error ER_ERROR_WHEN_EXECUTING_COMMAND
SELECT j_options('jdbc:default:connection?sessionVariables=a=1');
SELECT j_options('jdbc:default:connection?useServerPrepStmts=true');

--echo # A procedure's SQL may change data
CALL j_insert(5);
SELECT * FROM t1;

--echo # The caller's transaction: its uncommitted row, still open after
CREATE PROCEDURE j_rows(INOUT r TEXT) READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.rows';
DELETE FROM t1;
# With a transaction open, a SELECT through the view protocol's view keeps
# the view's metadata lock, and the protocol's DROP VIEW on its other
# connection waits for it for ever
--disable_view_protocol
BEGIN;
INSERT INTO t1 VALUES (1);
SET @r= '';
CALL j_rows(@r);
SELECT @r AS `rows:autocommit:in_transaction:getAutoCommit`, @@in_transaction;
ROLLBACK;
SELECT COUNT(*) FROM t1;

--echo # Autocommit off is left so
SET autocommit= 0;
INSERT INTO t1 VALUES (2);
CALL j_rows(@r);
SELECT @r AS `rows:autocommit:in_transaction:getAutoCommit`, @@autocommit,
       @@in_transaction;
ROLLBACK;
SET autocommit= 1;
--enable_view_protocol

--echo # The session's settings are as they were
SET @mode= @@sql_mode, @cs= @@character_set_client,
    @coll= @@collation_connection;
CALL j_rows(@r);
SELECT @@sql_mode = @mode, @@character_set_client = @cs,
       @@collation_connection = @coll;

--echo # The routine's own SET runs
CREATE PROCEDURE j_set() CONTAINS SQL
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.setVariable';
SET @from_java= NULL;
CALL j_set();
SELECT @from_java;

--echo # A statement prepared in the server
CREATE PROCEDURE j_insert_ps(v BIGINT) MODIFIES SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.insertServerPrepared';
CALL j_insert_ps(7);
SELECT * FROM t1 ORDER BY a;
DELETE FROM t1;

--echo # Text in and out
SET NAMES utf8mb4;
CREATE TABLE t2 (s VARCHAR(20) CHARACTER SET utf8mb4);
CREATE PROCEDURE j_text(INOUT r TEXT CHARACTER SET utf8mb4) MODIFIES SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.text';
SET @r= 'grüße 🐬';
CALL j_text(@r);
SELECT @r, HEX(s) FROM t2;
DROP TABLE t2;
SET NAMES latin1;

--echo # Two connections at once
CREATE FUNCTION j_two() RETURNS TEXT READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.twoAtOnce';
SELECT j_two();

--echo # Closing the connection leaves the caller's transaction open
CREATE PROCEDURE j_close(INOUT r TEXT) READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.closeInTransaction';
--disable_view_protocol
SET autocommit= 0;
INSERT INTO t1 VALUES (3);
CALL j_close(@r);
SELECT @r, COUNT(*), @@in_transaction FROM t1;
ROLLBACK;
SELECT COUNT(*) FROM t1;
SET autocommit= 1;
--enable_view_protocol

--echo # Over 16 MB, a result and a parameter (max_allowed_packet is 64 MB)
CREATE FUNCTION j_big_result(n INT) RETURNS BIGINT READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.bigResult';
CREATE PROCEDURE j_big_parameter(n INT, url TEXT) MODIFIES SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.bigParameter';
SELECT j_big_result(17000000);
CREATE TABLE t3 (s LONGTEXT) ENGINE=InnoDB;
CALL j_big_parameter(17000000, 'jdbc:default:connection');
CALL j_big_parameter(17000001, 'jdbc:default:connection?useServerPrepStmts=true');
SELECT LENGTH(s) FROM t3 ORDER BY 1;
DROP TABLE t3;
DROP PROCEDURE j_big_parameter;
DROP FUNCTION j_big_result;

--echo # A batch, prepared by Connector/J and by the server
CREATE PROCEDURE j_batch(n INT, url TEXT) MODIFIES SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.batch';
DELETE FROM t1;
CALL j_batch(500, 'jdbc:default:connection');
SELECT COUNT(*), SUM(a) FROM t1;
DELETE FROM t1;
CALL j_batch(500, 'jdbc:default:connection?useServerPrepStmts=true');
SELECT COUNT(*), SUM(a) FROM t1;
DELETE FROM t1;
DROP PROCEDURE j_batch;

--echo # KILL QUERY ends a statement the routine waits for
CREATE FUNCTION j_sleep(n INT) RETURNS INT READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.sleep';
connect (con1,localhost,root);
let $id= `SELECT CONNECTION_ID()`;
let $start= `SELECT UNIX_TIMESTAMP()`;
send SELECT j_sleep(100);
connection default;
let $wait_condition= SELECT COUNT(*) = 1 FROM information_schema.PROCESSLIST
  WHERE ID = $id AND STATE = 'User sleep';
--source include/wait_condition.inc
--replace_result $id ID
eval KILL QUERY $id;
connection con1;
--error ER_QUERY_INTERRUPTED,ER_ERROR_WHEN_EXECUTING_COMMAND
reap;
let $soon= `SELECT UNIX_TIMESTAMP() - $start < 60`;
--echo # Ended within a minute: $soon
disconnect con1;
connection default;
DROP FUNCTION j_sleep;

--echo # A connection kept for a later call doesn't work there
CREATE FUNCTION j_keep() RETURNS TEXT READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.keep';
CREATE FUNCTION j_use_kept() RETURNS TEXT READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.useKept';
SELECT j_keep();
SELECT j_use_kept();
DROP FUNCTION j_use_kept;
DROP FUNCTION j_keep;

--echo # A Java procedure which calls another through JDBC
CREATE PROCEDURE j_inner(OUT x TEXT) READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.inner';
CREATE PROCEDURE j_outer(INOUT r TEXT) READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.callInner';
CALL j_outer(@r);
SELECT @r;
DROP PROCEDURE j_outer;
DROP PROCEDURE j_inner;

--echo # A function's SQL may not use tables (open item 27)
CREATE FUNCTION j_tables() RETURNS TEXT READS SQL DATA
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.tableCount';
--replace_regex /Java: .*(SQL of an external routine with tables or routines).*/Java: ... \1/
--error ER_ERROR_WHEN_EXECUTING_COMMAND
SELECT j_tables();
DROP FUNCTION j_tables;

--echo # Any other URL is an ordinary connection, here to this server
CREATE FUNCTION j_remote(u TEXT) RETURNS TEXT NO SQL
  LANGUAGE Java EXTERNAL NAME 'PsmJdbc.remote';
--replace_result $MASTER_MYPORT PORT
--replace_regex /connection [0-9]+ /connection N /
eval SELECT j_remote('jdbc:mariadb://127.0.0.1:$MASTER_MYPORT/test?user=root') AS remote;
DROP FUNCTION j_remote;

DROP PROCEDURE j_close;
DROP FUNCTION j_two;
DROP PROCEDURE j_text;
DROP PROCEDURE j_insert_ps;
DROP PROCEDURE j_set;
DROP PROCEDURE j_rows;
DROP PROCEDURE j_insert;
DROP FUNCTION j_options;
DROP FUNCTION j_thread;
DROP FUNCTION j_nosql;
DROP FUNCTION j_same;
DROP TABLE t1;

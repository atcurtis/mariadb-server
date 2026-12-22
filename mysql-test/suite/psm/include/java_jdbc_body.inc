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
SET autocommit= 0;
INSERT INTO t1 VALUES (3);
CALL j_close(@r);
SELECT @r, COUNT(*), @@in_transaction FROM t1;
ROLLBACK;
SELECT COUNT(*) FROM t1;
SET autocommit= 1;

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

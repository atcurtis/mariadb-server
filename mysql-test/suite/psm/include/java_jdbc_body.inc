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

DROP PROCEDURE j_insert;
DROP FUNCTION j_options;
DROP FUNCTION j_thread;
DROP FUNCTION j_nosql;
DROP FUNCTION j_same;
DROP TABLE t1;

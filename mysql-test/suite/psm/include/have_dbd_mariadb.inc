--disable_query_log
CREATE FUNCTION test.have_dbd() RETURNS INT
  LANGUAGE Perl NO SQL EXTERNAL NAME 'MySQLUDF::test_dbd_mysql';
let $have_dbd= `SELECT test.have_dbd() = 1`;
DROP FUNCTION test.have_dbd;
--enable_query_log
if (!$have_dbd)
{
  --skip Needs DBD::MariaDB
}

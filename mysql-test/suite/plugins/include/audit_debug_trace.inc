# Runs $statement and shows the debug events it raised. The caller has
# delimiter //
--delimiter ;
--echo # $statement
--disable_query_log
SET audit_debug_test_trace= ON;
if ($error)
{
  --error $error
  eval $statement;
}
if (!$error)
{
  eval $statement;
}
SET audit_debug_test_trace= OFF;
--enable_query_log
let $datadir= `SELECT @@datadir`;
--echo # events:
--cat_file $datadir/audit_debug_test.log
--echo # end
let $error=;
--delimiter //

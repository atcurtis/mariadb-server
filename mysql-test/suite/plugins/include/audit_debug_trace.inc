# Runs $statement and shows the debug events it raised. The caller has
# delimiter //
--delimiter ;
--echo # $statement
--disable_query_log
# Without it there are no events
SET debug_dap_cookie= 'test';
# Those would execute it more than once
--disable_ps2_protocol
--disable_view_protocol
--disable_cursor_protocol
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
--enable_cursor_protocol
--enable_view_protocol
--enable_ps2_protocol
--enable_query_log
let $datadir= `SELECT @@datadir`;
--echo # events:
--cat_file $datadir/audit_debug_test.log
--echo # end
let $error=;
--delimiter //

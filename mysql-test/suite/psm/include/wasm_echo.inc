# The function $name: a value of the SQL type $type through the export
# $export of the library types
--disable_query_log
eval CREATE OR REPLACE FUNCTION $name(a $type) RETURNS $type NO SQL
  LANGUAGE Wasm USING (types) EXTERNAL NAME '$export';
--enable_query_log
--echo $name: $type as $export

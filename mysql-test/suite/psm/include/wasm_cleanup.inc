# Drops every routine and library of the database test
--disable_query_log
let $drop= 1;
while ($drop)
{
  let $drop= `SELECT CONCAT('DROP ', type, ' `', name, '`') FROM mysql.proc
              WHERE db = 'test' ORDER BY type = 'LIBRARY' LIMIT 1`;
  if ($drop)
  {
    eval $drop;
  }
}
--enable_query_log

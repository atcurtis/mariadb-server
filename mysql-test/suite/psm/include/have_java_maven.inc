# Skips the test if the Java plugin has no pom libraries: java_udf_maven.jar
# is built only where the Maven Resolver packages are
--disable_query_log
--disable_result_log
--error 0,ER_ERROR_WHEN_EXECUTING_COMMAND
CREATE LIBRARY have_java_maven LANGUAGE Java AS '<project><modelVersion>4.0.0</modelVersion><groupId>t</groupId><artifactId>t</artifactId><version>1</version></project>';
let $no_maven= `SELECT $mysql_errno <> 0`;
--error 0,ER_SP_DOES_NOT_EXIST
DROP LIBRARY IF EXISTS have_java_maven;
--enable_result_log
--enable_query_log
if ($no_maven)
{
  --skip Needs the Maven Resolver packages
}

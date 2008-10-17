#!/bin/sh
jar cvf java_udf.jar ./com/mysql/udf/*.class
jar cvf java_udf.src.jar ./com/mysql/udf/*.java

jar cvf java_udf_util.jar ./com/mysql/udf/util/*.class
jar cvf java_udf_util.src.jar ./com/mysql/udf/util/*.java

jar cvf java_udf_example.jar ./com/mysql/udf/example/*.class
jar cvf java_udf_example.src.jar ./com/mysql/udf/example/*.java

jar cvf java_udf_test.jar ./com/mysql/jnitest/TestObject.class \
                          ./com/mysql/udf/test/*.class \
			  ./com/mysql/udf/test/util/*.class \
			  ./com/mysql/udf/test/example/*.class

jar cvf java_udf_test.src.jar ./com/mysql/jnitest/TestObject.java \
                              ./com/mysql/udf/test/*.java \
                              ./com/mysql/udf/test/util/*.java \
                              ./com/mysql/udf/test/example/*.java

# The test libraries' jars: psm_lib_a.jar (whose Class-Path names
# psm_lib_b.jar), psm_lib_b.jar, psm_lib_c.jar and psm_lib_d.jar (whose
# Class-Path names ../permitted/psm_lib_b.jar) in psm_library_dir, and
# psm_lib_b.jar in $MYSQLTEST_VARDIR/permitted
perl;
  use File::Path qw(rmtree);
  rmtree("$ENV{MYSQLTEST_VARDIR}/psm_lib");
  rmtree("$ENV{MYSQLTEST_VARDIR}/permitted");
EOF
let $libdir= $MYSQLTEST_VARDIR/psm_lib;
--mkdir $libdir
--mkdir $MYSQLTEST_VARDIR/permitted
--copy_file $PSMJAVA_PLUGIN_DIR/psm_lib_a.jar $libdir/psm_lib_a.jar
--copy_file $PSMJAVA_PLUGIN_DIR/psm_lib_b.jar $libdir/psm_lib_b.jar
--copy_file $PSMJAVA_PLUGIN_DIR/psm_lib_c.jar $libdir/psm_lib_c.jar
--copy_file $PSMJAVA_PLUGIN_DIR/psm_lib_d.jar $libdir/psm_lib_d.jar
--copy_file $PSMJAVA_PLUGIN_DIR/psm_lib_b.jar $MYSQLTEST_VARDIR/permitted/psm_lib_b.jar
# The user of the fence processes reads them, who may be another
--chmod 0755 $libdir
--chmod 0755 $MYSQLTEST_VARDIR/permitted
--chmod 0644 $libdir/psm_lib_a.jar
--chmod 0644 $libdir/psm_lib_b.jar
--chmod 0644 $libdir/psm_lib_c.jar
--chmod 0644 $libdir/psm_lib_d.jar
--chmod 0644 $MYSQLTEST_VARDIR/permitted/psm_lib_b.jar

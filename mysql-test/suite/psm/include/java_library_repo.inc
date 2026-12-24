# A Maven repository in files, $MYSQLTEST_VARDIR/repo: org.example:psm-lib-a:1.0
# (psm_lib_a.jar), which depends on org.example:psm-lib-b:1.0 (psm_lib_b.jar).
# $pom_a is a pom's <dependencies> on psm-lib-a, and the library's cache of
# artifacts, <psm_cache_dir>/java/.m2, starts empty.
let PSM_REPO= $MYSQLTEST_VARDIR/repo;
let PSM_M2= `SELECT CONCAT(@@psm_cache_dir, '/java/.m2')`;
perl;
  use File::Path qw(make_path rmtree);
  use File::Copy;
  my $repo= $ENV{PSM_REPO};
  rmtree($repo);
  rmtree($ENV{PSM_M2});
  sub artifact {
    my ($id, $jar, $dep)= @_;
    my $dir= "$repo/org/example/$id/1.0";
    make_path($dir);
    copy($jar, "$dir/$id-1.0.jar") or die "copy $jar: $!";
    open(my $p, '>', "$dir/$id-1.0.pom") or die;
    print $p "<project><modelVersion>4.0.0</modelVersion>",
      "<groupId>org.example</groupId><artifactId>$id</artifactId>",
      "<version>1.0</version>";
    print $p "<dependencies><dependency><groupId>org.example</groupId>",
      "<artifactId>$dep</artifactId><version>1.0</version></dependency>",
      "</dependencies>" if $dep;
    print $p "</project>\n";
    close($p);
  }
  artifact('psm-lib-a', "$ENV{PSMJAVA_PLUGIN_DIR}/psm_lib_a.jar", 'psm-lib-b');
  artifact('psm-lib-b', "$ENV{PSMJAVA_PLUGIN_DIR}/psm_lib_b.jar", undef);
EOF
let $pom_a= <dependencies><dependency><groupId>org.example</groupId><artifactId>psm-lib-a</artifactId><version>1.0</version></dependency></dependencies>;

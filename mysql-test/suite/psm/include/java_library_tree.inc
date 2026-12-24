# What the Java plugin keeps of a library: the jars of the copy its link
# names, how many copies of it there are, and whether the copy is another
# since the last look. In: $library, the library's name in the database
# test.
let LIBRARY_NAME= $library;
let LIBRARY_CACHE= `SELECT @@psm_cache_dir`;
perl;
  my $name= $ENV{LIBRARY_NAME};
  my $base= "$ENV{LIBRARY_CACHE}/java";
  my $seen= "$ENV{MYSQLTEST_VARDIR}/tmp/java_library_$name.gen";
  my $was= '';
  if (open(my $f, '<', $seen)) { $was= <$f>; close($f); }
  opendir(my $c, "$base/cache");
  my $copies= grep { /^test\.\Q$name\E\.\d{8}-\d{6}\.\d{9}$/ }
              (defined $c ? readdir($c) : ());
  my $target= readlink("$base/libs/test.$name");
  if (!defined $target) {
    print "$name: no copy; copies $copies\n";
    unlink($seen);
  } else {
    (my $copy= $target) =~ s{^\.\./cache/}{};
    opendir(my $d, "$base/cache/$copy/lib") or die "no lib in $copy";
    my @jars= sort grep { !/^\./ } readdir($d);
    closedir($d);
    my $changed= $was eq '' ? 'new' : $was eq $copy ? 'same' : 'changed';
    print "$name: @jars ($changed); copies $copies\n";
    open(my $f, '>', $seen) or die;
    print $f $copy;
    close($f);
  }
EOF

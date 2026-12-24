# What the JavaScript plugin keeps of a library: the files of the copy its
# link names, the entry module first, how many copies of it there are, and
# whether the copy is another since the last look. In: $library, the
# library's name in the database test.
let LIBRARY_NAME= $library;
let LIBRARY_CACHE= `SELECT @@psm_cache_dir`;
perl;
  use File::Find;
  my $name= $ENV{LIBRARY_NAME};
  my $base= "$ENV{LIBRARY_CACHE}/quickjs";
  my $seen= "$ENV{MYSQLTEST_VARDIR}/tmp/js_library_$name.gen";
  my $was= '';
  if (open(my $f, '<', $seen)) { $was= <$f>; close($f); }
  opendir(my $d, "$base/cache");
  my @copies= grep { /^test\.\Q$name\E\.\d{8}-\d{6}\.\d{9}$/ }
                (defined $d ? readdir($d) : ());
  my $copies= scalar(@copies);
  my $target= readlink("$base/libs/test.$name");
  if (!defined $target) {
    print "$name: no copy; copies $copies\n";
    unlink($seen);
  } else {
    (my $copy= $target) =~ s{^\.\./cache/}{};
    my $dir= "$base/cache/$copy";
    open(my $m, '<', "$dir/main") or die "no main in $dir";
    my $main= <$m>;
    close($m);
    my @files;
    find(sub { push @files, substr($File::Find::name,
                                   length("$dir/files") + 1) if -f $_ },
         "$dir/files");
    my $changed= $was eq '' ? 'new' : $was eq $copy ? 'same' : 'changed';
    print "$name: main $main; ", join(' ', sort @files),
          " ($changed); copies $copies\n";
    open(my $f, '>', $seen) or die;
    print $f $copy;
    close($f);
  }
EOF

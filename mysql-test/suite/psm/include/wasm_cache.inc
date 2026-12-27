# What the Wasm plugin keeps of a library: its compiled file and the modes,
# whether the file is another since the last look, and what else is in the
# directory. In: $library, the library's name in the database test.
let LIBRARY_NAME= $library;
let LIBRARY_CACHE= `SELECT @@psm_cache_dir`;
perl;
  my $name= $ENV{LIBRARY_NAME};
  my $dir= "$ENV{LIBRARY_CACHE}/wasm";
  my $seen= "$ENV{MYSQLTEST_VARDIR}/tmp/wasm_library_$name.seen";
  my $was= '';
  if (open(my $f, '<', $seen)) { $was= <$f>; close($f); }
  my @files= glob("$dir/test.$name.*");
  print "$name: ", scalar(@files), " files\n" if @files > 1;
  my @s= @files ? stat($files[0]) : ();
  if (!@s) {
    print "$name: no file\n";
    unlink($seen);
  } else {
    my $now= join('/', @s[1, 7, 9]);
    printf("%s: %s, mode %04o in %04o\n", $name,
           $was eq '' ? 'a file' : $was eq $now ? 'the same' : 'another',
           $s[2] & 07777, (stat($dir))[2] & 07777);
    open(my $f, '>', $seen) or die;
    print $f $now;
    close($f);
  }
  opendir(my $d, $dir);
  my @tmp= defined $d ? grep { /^\.tmp/ } readdir($d) : ();
  print "left behind: @tmp\n" if @tmp;
EOF

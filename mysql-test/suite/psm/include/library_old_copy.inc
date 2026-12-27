# The copy the JavaScript or the Java plugin has of a library, saved, or put
# back in place of the one it has: what a cache directory has which another
# one's load didn't reach. In: $library, its name in the database test,
# $plugin_dir, quickjs or java, and $old_copy, save, restore or
# restore_unversioned, which leaves out the copy's version.
let LIBRARY_NAME= $library;
let LIBRARY_CACHE= `SELECT @@psm_cache_dir`;
let LIBRARY_PLUGIN= $plugin_dir;
let LIBRARY_OLD= $old_copy;
perl;
  use File::Basename;
  use File::Copy;
  use File::Find;
  use File::Path qw(make_path rmtree);
  my $base= "$ENV{LIBRARY_CACHE}/$ENV{LIBRARY_PLUGIN}";
  my $link= "$base/libs/test.$ENV{LIBRARY_NAME}";
  my $saved= "$ENV{MYSQLTEST_VARDIR}/tmp/old_$ENV{LIBRARY_NAME}";
  sub copy_tree {
    my ($from, $to)= @_;
    find({no_chdir => 1, wanted => sub {
      my $name= substr($_, length($from));
      return if $name =~ m{^/(lock|zombie)\.};
      if (-d $_) { make_path("$to$name"); }
      else { copy($_, "$to$name") or die "$_: $!"; }
    }}, $from);
  }
  if ($ENV{LIBRARY_OLD} eq 'save') {
    my $copy= basename(readlink($link) || die "no link $link");
    rmtree($saved);
    copy_tree("$base/cache/$copy", "$saved/$copy");
  } else {
    my ($from)= glob("$saved/*");
    my $copy= basename($from);
    rmtree("$base/cache/$copy");
    copy_tree($from, "$base/cache/$copy");
    unlink("$base/cache/$copy/version")
      if $ENV{LIBRARY_OLD} eq 'restore_unversioned';
    unlink($link);
    symlink("../cache/$copy", $link) or die "symlink: $!";
  }
EOF

# The test reads /proc for the server's processes. Not by the name of the
# system (include/linux.inc), which a distribution's build may give as its
# own, such as debian-linux-gnu.
--perl
open(my $f, '>', "$ENV{MYSQLTEST_VARDIR}/tmp/have_proc.inc") or die;
print $f "let \$have_proc= " . (-r "/proc/self/stat" ? 1 : 0) . ";\n";
close($f);
EOF
--source $MYSQLTEST_VARDIR/tmp/have_proc.inc
if (!$have_proc)
{
  --skip Needs /proc
}

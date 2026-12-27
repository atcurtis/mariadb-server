# Sends $FMP_SIGNAL to the listener which fmp_listen.inc started as
# $FMP_NAME, and to its leaders
--perl
open(my $f, '<', "$ENV{MYSQLTEST_VARDIR}/tmp/$ENV{FMP_NAME}.pid") or die;
my $listener= <$f>; close $f;
opendir(my $d, '/proc') or die;
for my $pid (grep { /^\d+$/ } readdir($d))
{
  open(my $s, '<', "/proc/$pid/stat") or next;
  my $l= <$s>; close $s;
  kill($ENV{FMP_SIGNAL}, $pid)
    if $pid == $listener || $l =~ /\) \S (\d+)/ && $1 == $listener;
}
EOF

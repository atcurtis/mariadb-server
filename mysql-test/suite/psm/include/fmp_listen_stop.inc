# Ends the listener which fmp_listen.inc started as $FMP_NAME, and its
# leaders, which would otherwise go on with their connections. With $FMP_KEEP
# only the leaders: the listener goes on.
--perl
use File::Path qw(rmtree);
my $base= "$ENV{MYSQLTEST_VARDIR}/tmp/$ENV{FMP_NAME}";
open(my $f, '<', "$base.pid") or die; my $listener= <$f>; close $f;
sub parent { my ($pid)= @_; open(my $s, '<', "/proc/$pid/stat") or return 0;
             my $l= <$s>; return $l =~ /\) (\S) (\d+)/ && $1 ne 'Z' ? $2 : 0; }
opendir(my $d, '/proc') or die;
my @leaders= grep { /^\d+$/ && parent($_) == $listener } readdir($d);
closedir($d);
my @all= @leaders;
unshift(@all, $listener) unless $ENV{FMP_KEEP};
for my $pid (@all)
{
  open(my $c, '<', "/proc/$pid/comm") or next;
  die "$pid is not of mariadbfmp" unless <$c> =~ /^(\(fmp|mariadbfmp)/;
  kill($pid == $listener ? 'TERM' : 'KILL', $pid);
}
for my $pid (@all)
{
  for (1..200) { last unless parent($pid);
                 select(undef, undef, undef, 0.02); }
}
unless ($ENV{FMP_KEEP}) { unlink("$base.pid"); unlink("$base.log");
                         rmtree("$base.cache"); }
EOF

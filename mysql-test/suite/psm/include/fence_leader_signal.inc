# Sends signal $LEADER_SIGNAL (STOP or CONT) to the server's fmp leader,
# if it has one (for STOP it must),
# the child of the server named "(fmp leader)"; the server's pid is in
# $SERVER_PID_FILE
--perl
open(my $f, '<', $ENV{SERVER_PID_FILE}) or die;
my $server= <$f>; chomp $server; close $f;
my $leader;
opendir(my $d, '/proc') or die;
for my $p (grep { /^\d+$/ } readdir($d))
{
  open(my $s, '<', "/proc/$p/stat") or next;
  my $stat= <$s>; close $s;
  next unless $stat =~ /\) \S (\d+) / && $1 == $server;
  open(my $c, '<', "/proc/$p/cmdline") or next;
  my $cmd= <$c>; close $c;
  $leader= $p if defined $cmd && $cmd =~ /^\(fmp leader\)/;
}
closedir($d);
# One which was let go has gone: CONT has nothing to do then
die "no fmp leader" unless $leader || $ENV{LEADER_SIGNAL} ne 'STOP';
kill($ENV{LEADER_SIGNAL}, $leader) or die if $leader;
EOF

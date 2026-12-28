# Prints which listener of fmp_listen.inc the fence process $FENCE_PID is
# under, or that it is the server's own
--let SERVER_PID_FILE= `SELECT @@pid_file`
--perl
sub parent { my ($pid)= @_; open(my $s, '<', "/proc/$pid/stat") or return 0;
             my $l= <$s>; return $l =~ /\) \S (\d+)/ ? $1 : 0; }
my %whose;
for my $file (glob("$ENV{MYSQLTEST_VARDIR}/tmp/fmp_*.pid"))
{
  open(my $f, '<', $file) or next;
  my ($name)= $file =~ m{([^/]+)\.pid$};
  $whose{<$f>}= $name;
}
open(my $f, '<', $ENV{SERVER_PID_FILE}) or die; my $server= <$f>; chomp $server;
$whose{$server}= 'the server';
print "$ENV{FENCE_NAME}: a process of ",
      $whose{parent(parent($ENV{FENCE_PID}))} || 'nobody known', "\n";
EOF

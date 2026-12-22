# Waits until the process $FENCE_PID has ended: it is a zombie, or gone.
# A process killed from outside is not ended when kill returns.
--perl
my $pid= $ENV{FENCE_PID};
for (1..100)
{
  my $state= '';
  if (open(my $stat, '<', "/proc/$pid/stat"))
  {
    my $line= <$stat>;
    close($stat);
    $state= $1 if $line =~ /\) (\S)/;
  }
  last if $state eq '' || $state eq 'Z';
  select(undef, undef, undef, 0.05);
}
EOF

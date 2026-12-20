package PsmSlow;
# Too slow to load for a short time limit
our $state= 'half loaded';
my $end= time + 2;
1 while time < $end;
$state= 'ready';
sub state { return $state; }
1;

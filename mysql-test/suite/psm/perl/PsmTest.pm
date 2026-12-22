package PsmTest;
# Routines for the tests of the Perl plugin

use strict;
use warnings;

sub same { return $_[0]; }

# What Perl sees: a string of characters, or of bytes
sub describe($)
{
  my ($value)= @_;
  return 'undef' if !defined $value;
  return join(' ', length($value), map { sprintf '%x', ord } split //, $value);
}

sub all_bytes { return join '', map { chr } 0..255; }
sub is_all_bytes { return $_[0] eq all_bytes() ? 1 : 0; }
sub wide { return "\x{1F42C}\x{FC}"; }
sub latin { return "\xFC"; }

# Prototypes
sub count_all(@)     { return scalar @_; }
sub optional($;$)    { return defined $_[1] ? "$_[0],$_[1]" : "$_[0] alone"; }
sub double(\$)       { ${$_[0]}*= 2; return undef; }
sub out_null(\$)     { ${$_[0]}= undef; return undef; }
sub sort_all(\@)     { @{$_[0]}= sort { $a <=> $b } @{$_[0]}; return undef; }
sub mixed($\$)       { my ($add, $ref)= @_; $$ref+= $add; return undef; }
sub wants_hash(\%)   { return 1; }
sub wants_two($$)    { return 1; }

# Errors
sub fail             { die "it is $_[0]\n"; }
sub fail_object      { die { code => 42 }; }
sub warns            { warn "only a warning\n"; return 'still here'; }

# Odd results
sub empty_array      { return []; }
sub empty_hash       { return {}; }
sub array_of_empty   { return [[], []]; }
sub ragged           { return [[1, 2, 3], [4], [], [5, undef]]; }
sub code             { return ref sub { 1 }; }
sub object           { return PsmTest::Thing->new('a thing'); }
sub array_of_objects { return [PsmTest::Thing->new('x'), undef]; }
sub nul              { return "a\0b"; }
sub quarter          { return 1 / 4; }
sub nested_cell      { return { list => ref [1], none => undef, s => \'ref' }; }
sub long_text        { return 'x' x $_[0]; }
sub nothing          { return; }
sub rows($)          { return [map { [$_, "row $_"] } 1 .. $_[0]]; }
sub people           { return [{ name => 'Arthur', id => 1 }, { id => 2, name => "Zaphod \x{FC}" }]; }
sub person($)        { return { name => 'Ford', id => $_[0] }; }

# JSON values are Perl data
sub json_keys($)     { return join ',', sort keys %{$_[0]}; }
sub json_kind($)     { return ref $_[0] || (defined $_[0] ? 'scalar' : 'undef'); }
sub json_grow(\$)    { push @{${$_[0]}}, scalar @{${$_[0]}}; return undef; }
sub json_true        { return \1; }
sub wide_rows        { return [{ "\x{FC}" => "\x{1F42C}" }, { b => "\xFC" }]; }

# The routine must not be able to use the context after, or instead of, the
# support module
sub forge
{
  my $address= 4096;
  my $context= bless \$address, 'MySQLUDF';
  return $context->store_string(-1, 'forged');
}

our $count= 0;
sub visits           { return ++$count; }

# Return when so many sessions are in here at the same time. If only one can be
# in Perl, they never are.
sub meet
{
  my ($file, $me, $all)= @_;
  my $end= time + 30;
  open my $fh, '>', "$file.$me" or die "$file.$me: $!\n";
  close $fh;
  while (time < $end)
  {
    return 'all here' if $all == grep { -e "$file.$_" } 1..$all;
    last if -e "$file.late";
    select undef, undef, undef, 0.01;
  }
  # The others need not wait too
  open $fh, '>', "$file.late";
  return 'nobody came';
}

# What could hurt the server
sub exit_now         { exit 3; }
sub exit_in_eval     { eval { exit 3 }; return 'still here'; }
sub forks
{
  my $pid= fork;
  die "fork: $!\n" if !defined $pid;
  return 'the child' if !$pid;
  waitpid $pid, 0;
  return 'the parent';
}
sub child_exits
{
  my $pid= fork;
  die "fork: $!\n" if !defined $pid;
  exit 7 if !$pid;
  waitpid $pid, 0;
  return 'status ' . ($? >> 8);
}
sub endless          { my $i= 0; $i++ while 1; }
sub endless_eval     { my $i= 0; while (1) { eval { $i++ while 1 }; } }
sub program_name     { $0= 'x' x 5000; return length $0; }
sub signals
{
  my @ignored;
  for my $set (0, 1)
  {
    $SIG{TERM}= $SIG{HUP}= 'IGNORE' if $set;
    open my $fh, '<', '/proc/self/status' or return 'same';
    push @ignored, grep { /^Sig(Ign|Cgt)/ } <$fh>;
  }
  return "@ignored[0,1]" eq "@ignored[2,3]" ? 'same' : "@ignored";
}
sub environment      { $ENV{PSM_TEST}= 'set'; return `echo "<\$PSM_TEST>"`; }

our $at_end;
sub exit_at_end      { $at_end= bless [], 'PsmTest::ExitAtEnd'; return 1; }
sub PsmTest::ExitAtEnd::DESTROY { exit 5; }

# Errors which are objects
sub error_dies       { die bless {}, 'PsmTest::ErrorDies'; }
sub error_exits      { die bless {}, 'PsmTest::ErrorExits'; }
sub error_false      { die bless {}, 'PsmTest::ErrorFalse'; }
sub error_undef      { die bless {}, 'PsmTest::ErrorUndef'; }
{
  package PsmTest::ErrorDies;
  use overload '""' => sub { die "no text\n" }, 'bool' => sub { die "no bool\n" };
  package PsmTest::ErrorExits;
  use overload '""' => sub { exit 4 }, 'bool' => sub { exit 4 };
  package PsmTest::ErrorFalse;
  use overload '""' => sub { 'the false error' }, 'bool' => sub { 0 };
  package PsmTest::ErrorUndef;
  use overload '""' => sub { undef }, 'bool' => sub { 1 };
}

# Each level needs the stack of the thread
sub deep_destroy
{
  my ($n)= @_;
  my $list;
  $list= bless { next => $list }, 'PsmTest::Node' for 1..$n;
  undef $list;
  return 'all gone';
}
sub PsmTest::Node::DESTROY { my $self= shift; delete $self->{next}; }
sub deep_text
{
  my ($n)= @_;
  my $nested= 'x';
  $nested= bless [$nested], 'PsmTest::Nested' for 1..$n;
  return length "$nested";
}
{
  package PsmTest::Nested;
  use overload '""' => sub { my $inner= $_[0][0]; return "<$inner>" };
}

# With another thread of Perl's
sub thread_sum
{
  require threads;
  my $thread= threads->create(sub { my $sum= 0; $sum+= $_ for 1..100000; $sum });
  return $thread->join;
}
sub thread_exits
{
  require threads;
  threads->create(sub { exit 3 })->join;
  return 'still here';
}
sub thread_is_slow
{
  require threads;
  threads->create(\&run_for, 1)->join;
  return 'still here';
}
sub thread_detached
{
  require threads;
  threads->create(\&run_for, 1)->detach;
  return 'detached';
}
sub run_for          { my $end= time + 1 + $_[0]; 1 while time < $end; }

# The block of sort() is a loop of its own for each comparison
sub long_sort
{
  my @sorted= sort { my ($x, $y)= ($a, $b); $x <=> $y }
              map { $_ * 7919 % 1000003 } 1..1000000;
  return scalar @sorted;
}

our $never;
sub endless_at_end   { $never= bless [], 'PsmTest::EndlessAtEnd'; return 1; }
sub PsmTest::EndlessAtEnd::DESTROY { 1 while 1; }

our $forks;
sub fork_at_end      { $forks= bless [$$], 'PsmTest::ForkAtEnd'; return 1; }
sub PsmTest::ForkAtEnd::DESTROY { my $pid= fork; waitpid $pid, 0 if $pid; }

# An audit trail: append a line to a file
sub audit
{
  my ($file, @values)= @_;
  open my $fh, '>>', $file or die "$file: $!\n";
  print $fh join("\t", map { $_ // 'NULL' } @values), "\n";
  close $fh or die "$file: $!\n";
  return;
}

package PsmTest::Thing;
use overload '""' => sub { return "<$_[0]{name}>" }, fallback => 1;
sub new { my ($class, $name)= @_; return bless { name => $name }, $class; }

1;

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

package PsmTest::Thing;
use overload '""' => sub { return "<$_[0]{name}>" }, fallback => 1;
sub new { my ($class, $name)= @_; return bless { name => $name }, $class; }

1;

package MyUDFExample;

use 5.008008;
use strict;
use warnings;
use Symbol qw(delete_package);

require Exporter;

our @ISA = qw(Exporter);

# Items to export into callers namespace by default. Note: do not export
# names by default without a very good reason. Use EXPORT_OK instead.
# Do not simply export all your public functions/methods/constants.

# This allows declaration       use MyUDFExample ':all';
# If you do not need this, moving things directly into @EXPORT or @EXPORT_OK
# will save memory.
our %EXPORT_TAGS = ( 'all' => [ qw(

) ] );

our @EXPORT_OK = ( @{ $EXPORT_TAGS{'all'} } );

our @EXPORT = qw(

);

our $VERSION = '0.01';

# Preloaded methods go here.

# FUNCTION my_reverse(IN string TEXT) RETURNS TEXT
sub my_reverse($)
{
  my($string)= @_;
#  print "foo\n";
  return reverse $string;
}

# PROCEDURE my_reverseproc(INOUT string TEXT)
sub my_reverseproc(\$)
{
  my($stringref)= @_;
  $$stringref= reverse $$stringref;
  # no resultsets
  return undef;
}

sub testhashresults()
{
  my %results= ();
  
  $results{'foo'}= 'foo data';
  $results{'bar'}= 'bar data';

  return \%results;
}

sub testarrayhashresults()
{
  my @results= ();
  
  my %row1= ();
  $row1{'foo'}= 'foo data';
  $row1{'bar'}= 'bar data';
  push @results, \%row1;

  my %row2= ();
  $row2{'foo'}= 'foo data';
  $row2{'wibble'}= 'ding';
  push @results, \%row2;

  my %row3= ();
  $row3{'foo'}= 1;
  $row3{'wibble'}= 2;
  $row3{'bar'}= 3;
  push @results, \%row3;

  return \@results;
}

sub testprimes($)
{
  my ($max_param)= @_;
  # code from http://timjoh.com/calculate-prime-numbers-with-perl/

  # The array where the primes will be stored
  my @primes = (2);
  # The maximum number of iterations
  my $max = int $max_param; 
  # The starting iteration
  my $i = 2; 
  # Whether the current loop is to be broken
  my $b = 1; 
  # Start the loop
  while ($i < $max) {
    my $n;
    # Check for each prime which has already been calculated
    foreach $n (@primes) {
      # If that prime is not divisible by the the current number..
      if (!($i % $n)) {
        # ..break the loop
        $b = 1;
        next;
      }
    }
    # If the loop was supposed to be broken,
    if ($b) {
      # reset $b
      $b = 0;
      # If not,
    } else {
      # add the number to the prime array
      push @primes, $i;
    }
    # Increment $i
    $i++;
  }
  return \@primes;
}

sub testprimes_vertical($)
{
  my ($max)= @_;
  my $primes= testprimes($max);
  my @resultset= ();
  foreach (@$primes)
  {
    my %row= (prime=>$_);
	push @resultset, \%row;
  }
  return \@resultset;
}

sub testmatrix($)
{
  my ($max_param)= @_;
  my $max= int $max_param;
  my @resultset= ();

  if ($max)
  {
    my @row= (1);
	push @row, 0 while $max > scalar @row;
	push @resultset, \@row;
  }
  
  while ($max > scalar @resultset)
  {
    my $previous= @resultset[(scalar @resultset) - 1];
    my @row= (1);
	while ($max > scalar @row)
	{
	  my $column= scalar @row;
	  my $value= $previous->[$column];
	  $value+= $previous->[$column - 1];
	  push @row, $value;
	}
	push @resultset, \@row;
  }
  
  return \@resultset;
}

1;
__END__
# Below is stub documentation for your module. You'd better edit it!

=head1 NAME

MyUDFExample - Perl extension for blah blah blah

=head1 SYNOPSIS

  use MyUDFExample;
  blah blah blah

=head1 DESCRIPTION

Stub documentation for MySQLUDF, created by h2xs. It looks like the
author of the extension was negligent enough to leave the stub
unedited.

Blah blah blah.

=head2 EXPORT

None by default.



=head1 SEE ALSO

Mention other useful documentation such as the documentation of
related modules or operating system documentation (such as man pages
in UNIX), or any relevant external documentation such as RFCs or
standards.

If you have a mailing list set up for your module, mention it here.

If you have a web site set up for your module, mention it here.

=head1 AUTHOR

Antony T Curtis, E<lt>antony@mysql.comE<gt>
     
=head1 COPYRIGHT AND LICENSE

Copyright (C) 2007 MySQL AB

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; version 2 of the License.


=cut
 

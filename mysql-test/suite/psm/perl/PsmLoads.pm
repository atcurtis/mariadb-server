# A module which runs SQL while it is loaded, and other routines with it
package PsmLoads;
use strict;
use DBI;

our @log;
{
  my $dbh= DBI->connect('DBI:MariaDB:', undef, undef,
                        { RaiseError => 1, PrintError => 0 });
  for my $sql ('CALL bad1()', 'CALL good1()', 'DO 1')
  {
    push @log, eval { $dbh->do($sql); 1 } ? "$sql works" : "$sql fails";
  }
}

sub result() { return { result => join ', ', @log } }
1;

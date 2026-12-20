package PsmDBI;
# Routines for the tests which use DBI
use strict;
use warnings;
use DBI;

our $freed= 0;
our $shared;

sub PsmDBI::Object::DESTROY { $freed++ }

# A program outside of the server sets these
our ($dsn, $user)= ('DBI:MariaDB:database=test', undef);

sub connection
{
  return DBI->connect($dsn, $user, undef,
                      { RaiseError => 1, PrintError => 0, @_ });
}

# The message without the place in this file
sub message
{
  my $error= shift;
  $error=~ s/ at \S+ line \d+\.?\n?//g;
  return $error;
}

# What a routine can do

sub value($) { my $o= bless [], 'PsmDBI::Object'; return "value of $_[0]" }
sub dies($) { my $o= bless [], 'PsmDBI::Object'; die "died in $_[0]\n" }
sub exits($) { my $o= bless [], 'PsmDBI::Object'; exit 3 }
sub exits_in_eval($)
{
  my $o= bless [], 'PsmDBI::Object';
  eval { exit 3 };
  eval { exit 4 };
  return 'still here';
}
sub exits_in_sort($)
{
  my $o= bless [], 'PsmDBI::Object';
  my @a= sort { exit 5 } 3, 2, 1;
  return 'still here';
}
sub loops($) { my $o= bless [], 'PsmDBI::Object'; while (1) { eval { 1 while 1 } } }

sub PsmDBI::Slow::DESTROY { while (1) { eval { 1 while 1 } } }
sub exits_slowly($) { my $o= bless [], 'PsmDBI::Slow'; exit 3 }

# Call another routine twice, and go on after it

sub outer($$)
{
  my ($name, $arg)= @_;
  my $o= bless [], 'PsmDBI::Object';
  my $dbh= connection();
  my @result= map {
    eval { $dbh->selectrow_array("SELECT $name(?)", undef, "$arg$_") } //
    '[' . message($@) . ']' } 1 .. 2;
  return { result => join ', ', 'outer', @result, 'end' };
}

sub freed() { my $n= $freed; $freed= 0; return $n }

# Run a query with itself and a smaller number as parameters, until it is 0
sub call($$)
{
  my ($query, $n)= @_;
  my $dbh= connection();
  $dbh->do('INSERT INTO test.t1 (b) VALUES (?)', undef, "before $n");
  $dbh->do($query, undef, $query, $n - 1) if $n;
  $dbh->do('INSERT INTO test.t1 (b) VALUES (?)', undef, "after $n");
  return undef;
}

# The locale belongs to Perl only while Perl runs
sub locale($)
{
  require POSIX;
  my $before= POSIX::setlocale(&POSIX::LC_NUMERIC(), 'C');
  my $dbh= connection();
  my ($n)= $dbh->selectrow_array('SELECT ' . $_[0]);
  my $after= POSIX::setlocale(&POSIX::LC_NUMERIC());
  return { result => "$before $after $n" };
}


# What programs do with DBI. The parameter is mariadb_server_prepare

sub show { return join ',', map { defined $_ ? $_ : 'undef' } @_ }
sub hex_of { return show(map { defined $_ ? uc unpack('H*', $_) : undef } @_) }

sub cases($)
{
  my ($prepare)= @_;
  my @result;
  my $dbh= connection(mariadb_server_prepare => $prepare);
  my $note= sub { push @result, [ @_ ] };

  $note->('server', $dbh->{mariadb_serverinfo} =~ /MariaDB/ ? 'yes' : 'no');
  $note->('ping', $dbh->ping ? 1 : 0);
  $note->('rows', $dbh->do('INSERT INTO t1 (b) VALUES (?), (?)', undef, 'one', undef));
  $note->('last_insert_id', $dbh->last_insert_id(undef, undef, 't1', undef));
  $note->('NULL', show($dbh->selectrow_array('SELECT b FROM t1 WHERE b IS NULL')));

  my $binary= pack 'C*', 0 .. 255;
  my $sth= $dbh->prepare('INSERT INTO t1 (c) VALUES (?)');
  $sth->bind_param(1, $binary, DBI::SQL_BLOB());
  $sth->execute;
  my ($back)= $dbh->selectrow_array('SELECT c FROM t1 WHERE c IS NOT NULL');
  $note->('binary', $back eq $binary ? 'same' : 'changed');

  my $text= "caf\x{e9} \x{20ac} \x{1f600}";
  $dbh->do('UPDATE t1 SET b = ? WHERE b = ?', undef, $text, 'one');
  ($back)= $dbh->selectrow_array('SELECT b FROM t1 WHERE b = ?', undef, $text);
  $note->('unicode', $back eq $text ? 'same' : 'changed');
  $note->('in the server',
          $dbh->selectrow_array('SELECT HEX(b) FROM t1 WHERE b LIKE ?', undef, 'caf%'));

  $dbh->do('DELETE FROM t1');
  $sth= $dbh->prepare('INSERT INTO t1 (a, b) VALUES (?, ?)');
  $sth->execute($_, "row $_") for 1 .. 3;
  $note->('selectall', join ';', map { show(@$_) }
          @{$dbh->selectall_arrayref('SELECT a, b FROM t1 ORDER BY a')});
  $note->('hashes', join ';', map { $_->{b} }
          @{$dbh->selectall_arrayref('SELECT a, b FROM t1 ORDER BY a', { Slice => {} })});

  # Two statements at the same time
  my $outer= $dbh->prepare('SELECT a FROM t1 ORDER BY a');
  my $inner= $dbh->prepare('SELECT b FROM t1 WHERE a = ?');
  my @both;
  $outer->execute;
  while (my ($a)= $outer->fetchrow_array)
  {
    $inner->execute($a);
    push @both, show($a, $inner->fetchrow_array);
    $inner->finish;
  }
  $note->('two statements', join ';', @both);

  $note->('types', show($dbh->selectrow_array(
    "SELECT CAST(-1 AS SIGNED), 18446744073709551615, 1.50, 2.5e0, DATE'2026-12-19', TIMESTAMP'2026-12-19 01:02:03.5', TIME'-10:00:01'")));
  $sth= $dbh->prepare('SELECT a AS x, b FROM t1');
  $sth->execute;
  $note->('names', show(@{$sth->{NAME}}));
  $sth->finish;

  $note->('found rows', $dbh->do("UPDATE t1 SET b = 'row 1' WHERE a = 1"));
  $note->('error', eval { $dbh->do('INSERT INTO t1 (a) VALUES (1)') } // message($@));
  $note->('state', show($dbh->err, $dbh->state));
  $note->('error in SQL', eval { $dbh->do('SELEC') } ? 'no' : $dbh->err);
  $note->('after it', $dbh->selectrow_array('SELECT COUNT(*) FROM t1'));
  return \@result;
}

# The same in a program outside of the server
sub outside
{
  my ($socket, $prepare)= @ARGV;
  ($dsn, $user)= ("DBI:MariaDB:database=test;mariadb_socket=$socket", 'root');
  binmode STDOUT, ':utf8';
  print join("\t", @$_), "\n" for @{cases($prepare)};
  connection()->do('DELETE FROM t1');
}

sub transaction($)
{
  my ($how)= @_;
  my $dbh= connection();
  $dbh->begin_work;
  $dbh->do('INSERT INTO t1 (b) VALUES (?)', undef, "to $how");
  $dbh->$how;
  return undef;
}

# The handle stays longer than the connection
our $kept;

sub keep($)
{
  my ($query)= @_;
  $kept ||= connection();
  my ($value)= eval { $kept->selectrow_array($query) };
  return { result => $value // message($@) };
}

sub cached($)
{
  my $dbh= DBI->connect_cached('DBI:MariaDB:database=test', undef, undef,
                               { RaiseError => 1, PrintError => 0 });
  return { result => $dbh->selectrow_array($_[0]) };
}

# The end comes while a result set is not read and a statement is prepared
sub unread()
{
  my $dbh= connection(mariadb_server_prepare => 1);
  my $sth= $dbh->prepare('SELECT seq FROM seq_1_to_1000');
  $sth->execute;
  my ($first)= $sth->fetchrow_array;
  return { result => $first };
}

sub changes()
{
  my $dbh= connection();
  $dbh->do('USE mysql');
  $dbh->do("SET NAMES latin1, sql_mode= 'ANSI_QUOTES'");
  return { result => show($dbh->selectrow_array(
    'SELECT DATABASE(), @@sql_mode, @@character_set_client')) };
}

sub large($)
{
  my ($size)= @_;
  my $dbh= connection();
  my ($a, $b)= $dbh->selectrow_array('SELECT LENGTH(?), ?', undef, 'x' x $size, 'y' x $size);
  return { result => "$a " . length $b };
}

# Both kinds of connection with the same driver
sub both($$)
{
  my ($port, $user)= @_;
  my $here= connection();
  my $there= DBI->connect("DBI:MariaDB:database=test;host=127.0.0.1;port=$port",
                          $user, '', { RaiseError => 1, PrintError => 0 });
  $here->begin_work;
  $here->do("INSERT INTO t1 (b) VALUES ('not visible')");
  my ($a)= $here->selectrow_array("SELECT COUNT(*) FROM t1 WHERE b = 'not visible'");
  my ($b)= $there->selectrow_array("SELECT COUNT(*) FROM t1 WHERE b = 'not visible'");
  my ($c)= $here->selectrow_array('SELECT CONNECTION_ID()');
  my ($d)= $there->selectrow_array('SELECT CONNECTION_ID()');
  $here->rollback;
  return { result => "here $a, there $b, " . ($c == $d ? 'same' : 'other') . ' session' };
}

# The rows of a query on another server, or here without a port
sub fetch($$)
{
  my ($port, $query)= @_;
  my $dbh= $port ?
           DBI->connect("DBI:MariaDB:database=test;host=127.0.0.1;port=$port",
                        'root', '', { RaiseError => 1, PrintError => 0 }) :
           connection();
  return $dbh->selectall_arrayref($query);
}

# Copy rows to another server, while the result here is open
sub copy($)
{
  my ($port)= @_;
  my $here= connection();
  my $there= DBI->connect("DBI:MariaDB:database=test;host=127.0.0.1;port=$port",
                          'root', '', { RaiseError => 1, PrintError => 0 });
  my $rows= $here->prepare('SELECT a, b FROM t1 ORDER BY a');
  my $insert= $there->prepare('INSERT INTO t2 VALUES (?, ?, @@port)');
  $rows->execute;
  while (my @row= $rows->fetchrow_array) { $insert->execute(@row) }
  eval { $there->do('INSERT INTO t2 VALUES (1, NULL, 0)') };
  my ($count)= $there->selectrow_array('SELECT COUNT(*) FROM t2');
  my $same= $here->selectrow_array('SELECT @@port') == $port ? 'same' : 'other';
  return { result => "$count rows, $same server", error => message($@) };
}

# Recursion

sub factorial($\$)
{
  my ($n, $result)= @_;
  if ($n < 2)
  {
    $$result= 1;
    return undef;
  }
  my $dbh= connection();
  $dbh->do('CALL factorial(?, @f)', undef, $n - 1);
  my ($f)= $dbh->selectrow_array('SELECT @f');
  $$result= $n * $f;
  return undef;
}

# Calls the next routine with itself at the end of the list
sub chain($$)
{
  my ($list, $n)= @_;
  my ($next, @rest)= split / /, $list;
  my $dbh= connection();
  $dbh->do('INSERT INTO t1 (b) VALUES (?)', undef, "perl $n");
  $dbh->do("CALL $next(?, ?)", undef, join(' ', @rest, $next), $n - 1) if $n;
  return undef;
}

# The same handle at every level, and a result set is open in between. DBI
# does not die in a method which is called while another one of the handle runs
sub deep($$)
{
  my ($n, $end)= @_;
  if (!$shared)
  {
    local $shared= connection();
    return deep($n, $end);
  }
  my $sth= $shared->prepare('SELECT seq FROM seq_1_to_3');
  $sth->execute;
  my ($a)= $sth->fetchrow_array;
  if ($n)
  {
    my $used= $shared;
    $used->do('CALL deep(?, ?)', undef, $n - 1, $end) // die $used->errstr . "\n";
  }
  elsif ($end eq 'exit')
  {
    exit 1;
  }
  elsif ($end eq 'loop')
  {
    while (1) { eval { 1 while 1 } }
  }
  elsif ($end eq 'disconnect')
  {
    $shared->disconnect;
  }
  elsif ($end eq 'undef')
  {
    undef $shared;
  }
  elsif ($end eq 'die')
  {
    die "at the bottom\n";
  }
  my ($b)= $sth->fetchrow_array;
  my ($c)= ($shared || connection())->selectrow_array('SELECT COUNT(*) FROM t1');
  connection()->do('INSERT INTO t1 (b) VALUES (?)', undef, "$n: $a $b $c");
  return undef;
}

sub depth($)
{
  my ($n)= @_;
  connection()->do('CALL depth(?)', undef, $n - 1) if $n;
  return undef;
}

# A handle of the caller loses its connection, and perhaps gets a new one
my $small;
sub small($$)
{
  my ($n, $again)= @_;
  return eval { $small->selectrow_array("SELECT REPEAT('x', 100000)") };
}
sub small_outer($)
{
  my ($again)= @_;
  my @result;
  local $SIG{__WARN__}= sub {};
  $small= DBI->connect("$dsn;mariadb_max_allowed_packet=16384", $user, undef,
                       { RaiseError => 1, PrintError => 0 });
  push @result, eval { $small->do('CALL small(1, ?)', undef, $again); 1 } ?
    'works' : message($@);
  push @result, eval { $small->selectrow_array('SELECT 2') } // message($@);
  undef $small;
  push @result, connection()->selectrow_array('SELECT 3');
  return { result => join ', ', @result };
}

# The database
sub use_db($$)
{
  my ($db, $sql)= @_;
  my $dbh= connection();
  $dbh->do("USE $db");
  $dbh->do($sql);
  return undef;
}
my $callers;
sub use_callers($) { $callers->do("USE $_[0]"); return undef }
sub lends($)
{
  my ($db)= @_;
  $callers= connection();
  $callers->do('CALL use_callers(?)', undef, $db);
  my ($now)= $callers->selectrow_array('SELECT DATABASE()');
  undef $callers;
  return { result => $now };
}

sub many($)
{
  my ($n)= @_;
  my $dbh= connection();
  my $sum= 0;
  my $sth= $dbh->prepare('SELECT ? + 1');
  for my $i (1 .. $n)
  {
    $sth->execute($i);
    $sum+= ($sth->fetchrow_array)[0];
  }
  return { result => $sum };
}

1;

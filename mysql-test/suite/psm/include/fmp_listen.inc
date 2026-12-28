# Starts mariadbfmp --listen on $MYSQLTEST_VARDIR/tmp/$FMP_NAME.sock with
# $FMP_OPTIONS, and waits until it answers. fmp_listen_stop.inc ends it. It
# has a cache directory of its own, unless $FMP_NO_CACHE_DIR.
--let FMP_PLUGIN_DIR= `SELECT @@plugin_dir`
--perl
use IO::Socket::UNIX;
my $base= "$ENV{MYSQLTEST_VARDIR}/tmp/$ENV{FMP_NAME}";
my $path= "$base.sock";
my @options= split(' ', $ENV{FMP_OPTIONS} || '');
unshift(@options, "--cache-dir=$base.cache") unless $ENV{FMP_NO_CACHE_DIR};
my $pid= fork();
die "fork: $!" unless defined $pid;
if (!$pid)
{
  open(STDIN, '<', '/dev/null');
  open(STDOUT, '>>', "$base.log") or die;
  open(STDERR, '>&', \*STDOUT);
  alarm(900);                   # its end, if the test fails before its own
  exec($ENV{PSM_FENCE}, "--listen=$path",
       "--plugin-dir=$ENV{FMP_PLUGIN_DIR}", @options) or exit 1;
}
open(my $f, '>', "$base.pid") or die; print $f $pid; close $f;
for (1..200)
{
  exit 0 if IO::Socket::UNIX->new(Peer => $path);
  select(undef, undef, undef, 0.05);
}
die "mariadbfmp --listen=$path doesn't answer";
EOF

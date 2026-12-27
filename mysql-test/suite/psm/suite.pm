package My::Suite::Psm;

@ISA = qw(My::Suite);

use File::Basename;

# The modules of the Perl language: for the server, and for the tests
my $source = "$::glob_mysql_test_dir/../plugin/perl_udf";
$ENV{PSMPERL_PLUGIN} = $ENV{PSM_PERL_SO} || '';
$ENV{PSMPERL_PLUGIN_OPT} = '--plugin-maturity=experimental';
$ENV{PSMPERL_PLUGIN_DIR} = join ':', grep { -d }
  $source, "$::plugindir/perl", "$::glob_mysql_test_dir/suite/psm/perl";

# The Java language, with its jars where they were built or installed
$ENV{PSMJAVA_PLUGIN} = $ENV{PSM_JAVA_SO} || '';
$ENV{PSMJAVA_PLUGIN_OPT} = '--plugin-maturity=experimental';
($ENV{PSMJAVA_PLUGIN_DIR}) = grep { -e "$_/jvm_options_test.cnf" }
  "$::bindir/plugin/java_udf", "$::glob_mysql_test_dir/suite/psm/java";

# MariaDB Connector/J, if the test options of the Java language have it
$ENV{PSMJAVA_CONNECTORJ} = '';
if ($ENV{PSMJAVA_PLUGIN_DIR} &&
    open(my $options, '<', "$ENV{PSMJAVA_PLUGIN_DIR}/jvm_options_test.cnf")) {
  $ENV{PSMJAVA_CONNECTORJ} = 1 if grep { /mariadb-java-client/ } <$options>;
  close($options);
}

# The JavaScript language, on QuickJS
$ENV{PSMJS_PLUGIN} = $ENV{PSM_QUICKJS_SO} || '';
$ENV{PSMJS_PLUGIN_OPT} = '--plugin-maturity=experimental';

# The Wasm language, on Wasmtime
$ENV{PSMWASM_PLUGIN} = $ENV{PSM_WASM_SO} || '';
$ENV{PSMWASM_PLUGIN_OPT} = '--plugin-maturity=experimental';

# The fence program, where it was built or where mariadbd is installed
# (as find_mysqld() looks for that); none on Windows
$ENV{PSM_FENCE} = My::Find::my_find_bin($::bindir,
  ["extra/mariadbfmp", "sql", "libexec", "sbin", "bin"], ["mariadbfmp"],
  My::Find::NOT_REQUIRED());
# It does not run as root, so the tests which need it are skipped then
$ENV{PSM_FENCE} = '' if $> == 0;
# Fencing is off by default: the suite turns it on where there is mariadbfmp
$ENV{PSM_FENCE_ON} = $ENV{PSM_FENCE} ? '--psm-fence' : '--skip-psm-fence';

# With psm_fence_socket, here as anywhere without root
push @::global_suppressions, qr/The fmp on \S+ runs as the server's user/,
  qr/psm_fence_socket is set, but psm_fence is OFF/;

sub skip_combinations {
  my %skip;
  $skip{'include/have_psmperl_plugin.inc'} = 'Needs the psm_perl plugin'
    unless $ENV{PSM_PERL_SO};
  $skip{'include/have_psmjava_plugin.inc'} = 'Needs the psm_java plugin'
    unless $ENV{PSM_JAVA_SO};
  $skip{'include/have_psmjavascript_plugin.inc'} =
    'Needs the psm_quickjs plugin' unless $ENV{PSM_QUICKJS_SO};
  $skip{'include/have_psmwasm_plugin.inc'} = 'Needs the psm_wasm plugin'
    unless $ENV{PSM_WASM_SO};
  # The tests run in the server, and fenced where there is mariadbfmp
  $skip{'combinations'} = [ 'fenced' ] unless $ENV{PSM_FENCE};
  %skip;
}

bless { };


package My::Suite::Psm;

@ISA = qw(My::Suite);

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

# The JavaScript language, on QuickJS
$ENV{PSMJS_PLUGIN} = $ENV{PSM_QUICKJS_SO} || '';
$ENV{PSMJS_PLUGIN_OPT} = '--plugin-maturity=experimental';

sub skip_combinations {
  my %skip;
  $skip{'include/have_psmperl_plugin.inc'} = 'Needs the psm_perl plugin'
    unless $ENV{PSM_PERL_SO};
  $skip{'include/have_psmjava_plugin.inc'} = 'Needs the psm_java plugin'
    unless $ENV{PSM_JAVA_SO};
  $skip{'include/have_psmjavascript_plugin.inc'} =
    'Needs the psm_quickjs plugin' unless $ENV{PSM_QUICKJS_SO};
  %skip;
}

bless { };


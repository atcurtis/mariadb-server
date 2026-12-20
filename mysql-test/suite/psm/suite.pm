package My::Suite::Psm;

@ISA = qw(My::Suite);

# The modules of the Perl language: for the server, and for the tests
my $source = "$::glob_mysql_test_dir/../plugin/perl_udf";
$ENV{PSMPERL_PLUGIN} = $ENV{PSM_PERL_SO} || '';
$ENV{PSMPERL_PLUGIN_OPT} = '--plugin-maturity=experimental';
$ENV{PSMPERL_PLUGIN_DIR} = join ':', grep { -d }
  $source, "$::plugindir/perl", "$::glob_mysql_test_dir/suite/psm/perl";

sub skip_combinations {
  my %skip;
  $skip{'include/have_psmperl_plugin.inc'} = 'Needs the psm_perl plugin'
    unless $ENV{PSM_PERL_SO};
  %skip;
}

bless { };


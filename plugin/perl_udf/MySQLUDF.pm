package MySQLUDF;
# Copyright (c) 2007-2012 Antony T Curtis
# All rights reserved.
# 
# Redistribution and use in source and binary forms, with or without
# modification, are permitted provided that the following conditions are
# met:
# 
#     * Redistributions of source code must retain the above copyright
# notice, this list of conditions and the following disclaimer.
# 
#     * Neither the name of External Language Stored Procedures for
# MySQL nor the names of its contributors may be used to endorse or
# promote products derived from this software without specific prior
# written permission.
# 
# THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
# "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
# LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
# A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
# OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
# SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
# LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
# DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
# THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
# (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
# OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

use 5.008008;
use strict;
use warnings;
use Symbol qw(delete_package);
use B ();
use JSON::PP ();
use Math::BigFloat ();

require Exporter;

our @ISA = qw(Exporter);

# Items to export into callers namespace by default. Note: do not export
# names by default without a very good reason. Use EXPORT_OK instead.
# Do not simply export all your public functions/methods/constants.

our @EXPORT_OK = qw(  );

our @EXPORT = qw(
  find_udf_routine
  exec_udf_routine
);

our $VERSION = '0.01';

require XSLoader;
XSLoader::load('MySQLUDF', $VERSION);

# exit() in a thread which a routine has started ends only this thread
our $child_thread;
BEGIN
{
  no warnings 'once';
  *CORE::GLOBAL::exit= sub (;$)
  {
    my $status= @_ ? $_[0] : 0;
    'threads'->exit($status) if $child_thread;
    CORE::exit($status);
  };
}

our %Cache;
our %Stat;

# JSON values are Perl data: decoded for the routine, encoded from it. Keys
# in order, so the same data gives the same text.
our $JSON= JSON::PP->new->allow_nonref->allow_bignum->canonical;

# The SQL type of a parameter or result is JSON
sub is_json($)
{
  my $type= shift;
  return defined $type && $type eq 'json';
}

# What kind of number the SQL type is, as SHOW CREATE writes it: 'signed',
# 'unsigned', 'double' or 'decimal'; undef for any other type
sub number_kind($)
{
  my $type= shift;
  return undef if !defined $type;
  return 'unsigned' if $type =~ /^(year|bit)\b/ ||
    ($type =~ /^(tinyint|smallint|mediumint|int|bigint)\b/ &&
     $type =~ /\bunsigned\b/);
  return 'signed' if $type =~ /^(tinyint|smallint|mediumint|int|bigint)\b/;
  return 'double' if $type =~ /^(float|double)\b/;
  return 'decimal' if $type =~ /^decimal\b/;
  return undef;
}

# An argument of a number type: from the server's number, not from its
# text. A DECIMAL is digits in the server, so a Math::BigFloat of them, which
# keeps every digit; it goes back as its digits.
sub number_arg($$$)
{
  my ($context, $idx, $kind)= @_;
  return $context->val_integer($idx) if $kind eq 'signed';
  return $context->val_unsigned($idx) if $kind eq 'unsigned';
  return $context->val_double($idx) if $kind eq 'double';
  return Math::BigFloat->new($context->val_string($idx));
}

# Preloaded methods go here.

sub valid_package_name
{
  my($string)= @_;
  $string =~ s/([^A-Za-z0-9\/])/sprintf("_%2x",unpack("C",$1))/eg;
  # second pass only for words starting with a digit
  $string =~ s|/(\d)|sprintf("/_%2x",unpack("C",$1))|eg;
  # Dress it up as a real package name
  $string =~ s|/|::|g;
  return "MyUDF" . $string;
}



sub load_func {
  my ($filename,$funcname)= @_;
  my $package= valid_package_name($filename);
  
  if (defined $Stat{$package})
  {
    my $mtime = (stat $Stat{$package}->{FILENAME})[9];
    if (defined $mtime && $mtime > $Stat{$package}->{MTIME}) {
      print "Module has changed. Removing $filename from cache.\n";
      delete $INC{$Stat{$package}->{INC_KEY}};
      delete $Cache{$package};
    }
  }
  
  if (!defined $Cache{$package})
  {
    #This complex thing loads the module into a private package namespace
    my $handler= eval
      "package $package;".
      'my (%filename,$package,$mtime,$funcname);'.
      "require $filename;".
      'sub handler'.
      '{my($func)=shift;'.
      'die "routine $func not found\n" if eval "!defined &'.$filename.'::$func";'.
      'my $function= eval \'\\&'.$filename.'::\'.$func;'.
      'die "unknown error" if !defined $function;'.
      'my $prototype= prototype $function;'.
      'my @ref= ($function, $prototype);'.
      'return \@ref;'.
      '} return \&'.$package.'::handler;';
    if (my $error= $@)
    {
      # Else Perl refuses to load the module again after it was repaired
      delete @INC{grep { !defined $INC{$_} } keys %INC};
      die $error;
    }
    $Cache{$package}= $handler;

    # Find the module that we have just loaded and record
    # its timestamp for later comparisons.
    keys %INC; # else it goes on where the last search has ended
    while (my($key, $file) = each %INC) {
      my $mod = $key;
      $mod =~ s/\.pm$//;
      $mod =~ s/\//::/g;
      if ($mod eq $filename) {
        my %info = ();
        $info{INC_KEY} = $key;
        $info{FILENAME} = $file;
        $info{MTIME} = (stat $file)[9];
        $Stat{$package} = \%info;
        last;
      }
    }
  }
  my $func= $Cache{$package}->($funcname);
  return $func;
}

sub find_udf_routine
{
  my $udf_name= shift;
  die "unknown error" if !defined $udf_name;
  # It becomes a part of Perl code below, so it must be nothing but a name
  die "bad routine name" if
  !($udf_name=~ m/\A([A-Za-z_]\w*(?:::\w+)*)::([A-Za-z_]\w*)\z/a);
  my ($filename, $funcname)= ($1,$2);
  return load_func($filename,$funcname);
}


sub get_args
{
  my ($context, $types)= @_;
  my @values= ();
  
  my $arg_count= $context->get_arg_count();
  my $idx;

  for ($idx= 0; $idx < $arg_count; $idx++)
  {  
    my $arg= undef;
    if (!($context->val_null($idx)))
    {
      my $kind= number_kind($types->[$idx]);
      if ($kind)
      {
        $arg= number_arg($context, $idx, $kind);
      }
      else
      {
        $arg= $context->val_string($idx);
        $arg= $JSON->decode($arg) if is_json($types->[$idx]);
      }
    }
    push @values, $arg;
  }
  return @values;
}

sub handle_arg
{
  my ($prototype,$parameters,$references,$arguments,$index)= @_;

  if ('\$' eq $prototype)
  {
    my $value= $arguments->[$index];
    push @$references,$index;
    push @$parameters, \$value;
    $arguments->[$index++]= \$value;
  }
  elsif ('$' eq $prototype)
  {
    push @$parameters, $arguments->[$index++];
  }
  elsif ('\@' eq $prototype)
  {
    # One reference to an array of all which are left
    my @values= @$arguments[$index .. $#$arguments];
    push @$parameters, \@values;
    for (my $first= $index; $index < scalar @$arguments; $index++)
    {
      push @$references,$index;
      # The routine can replace the elements, so they are read afterwards
      $arguments->[$index]= [\@values, $index - $first];
    }
  }
  elsif ('@' eq $prototype)
  {
    while ($index < scalar @$arguments)
    {
      push @$parameters, $arguments->[$index++];
    }
  }
  else
  {
    die "Unsupported argument type in routine prototype"
  }
  return $index;
}

sub make_args
{
  my ($prototype,$arguments,$references)= @_;
  my @parameters= ();
  my $index= 0;

  while ( $prototype=~ m/\G(\\?[\$\@\%\&\*])/g )
  {
    die 'Insufficient number of parameters' if $index >= scalar @$arguments;
    $index= handle_arg($1, \@parameters, $references, $arguments, $index);
  }

  if ($prototype=~ m/;/)
  {
    $prototype= $';
    while ( $prototype=~ m/\G(\\?[\$\@\%\&\*])/g )
    {
      last if $index >= scalar @$arguments;
      $index= handle_arg($1, \@parameters, $references, $arguments, $index);
    }
  }

  # For now, just shove the surplus arguments on the stack
  while ($index < scalar @$arguments)
  {
    push @parameters, $arguments->[$index++];
  }

  return \@parameters;
}

sub send_elem($$;$$)
{
  my ($context,$elem,$idx,$type)= @_;
  $idx=-1 if !defined $idx;
  if (is_json($type))
  {
    # The data as it is: \1 and \0 are true and false in JSON
    return $context->store_null($idx) if !defined $elem;
    return $context->store_string($idx, $JSON->encode($elem));
  }
  $elem= $$elem while 'SCALAR' eq ref $elem;
  return $context->store_null($idx) if !defined $elem;
  # A number of Perl goes to the server as a number, not as its text
  if (!ref $elem)
  {
    my $flags= B::svref_2object(\$elem)->FLAGS;
    if (!($flags & B::SVf_POK))
    {
      if ($flags & B::SVf_IOK)
      {
        return $context->store_unsigned($idx, $elem)
          if $flags & B::SVf_IVisUV;
        return $context->store_integer($idx, $elem);
      }
      return $context->store_double($idx, $elem) if $flags & B::SVf_NOK;
    }
  }
  return $context->store_string($idx,"$elem");
}

sub send_row
{
  my ($context,$cols,$row)= @_;
  $context->row_prepare();
  foreach (@$cols)
  {
    return 1 if
    send_elem($context,$row->{$_});
  }
  return $context->row_send();
}

sub gather_columns
{
  my ($result,$row)= @_;
  foreach (keys %$row)
  {
    my $elem= $row->{$_};
    my $length= defined $elem ? length "$elem" : 0;
    next if (defined $result->{$_}) && ($length < $result->{$_});
    $result->{$_}= $length;
  } 
  return $result;
}


sub allref
{
  my ($data,$type)= @_;
  my $idx;
  for ($idx= 0; $idx < scalar @$data; $idx++)
  {
    return 0 if $type ne ref $data->[$idx];
  }
  return 1;
}

sub send_resultset($$;$)
{
  my ($context,$result,$cols)= @_;
  my $columns= {};
  my $idx;
  for ($idx= 0; $idx < scalar @$result; $idx++)
  {
    $columns= gather_columns($columns, $result->[$idx]);
  }
  if (!defined $cols)
  {
    my @sorted_cols= sort keys %$columns;
    $cols= \@sorted_cols;
  }
  # No column, no result set
  return if !@$cols;
  foreach (@$cols)
  {
    die "Unable to send column specifications" if
    $context->row_field("$_", 254, $columns->{$_});
  }
  for ($idx= 0; $idx < scalar @$result; $idx++)
  {
    die "Failed to send row result" if
    send_row($context,$cols,$result->[$idx]);
  }
  $context->row_send_eof();
}

sub exec_udf_routine
{
  my $context= shift;
  my $func= shift;
  
  die "undefined context" if !defined $context;
  die "undefined function" if !defined $func;

  my @arguments= get_args($context, $func->[2]);
  my $result= undef;
  
  if (defined $func->[1]) 
  {
    my @references= ();
    my $parameters= make_args($func->[1], \@arguments, \@references);

    $result= $func->[0]->(@$parameters);

    # If the prototype contains references, then we need 
    # to return values back to the caller.
    
    foreach (@references)
    {
      # [array, index] for \@, else a reference to the scalar for \$
      my $value= $arguments[$_];
      $value= 'ARRAY' eq ref $value ? $value->[0]->[$value->[1]] : $$value;
      die "Failed to store back parameter $_" if
      send_elem($context, $value, $_, $func->[2]->[$_]);
    }
  }
  else
  {
    # We don't have a function prototype so assume the
    # simple case of a simple function call...
    $result= $func->[0]->(@arguments);
  }

  # A JSON result is the data, also when it is a reference
  if ($context->is_function() && is_json($func->[3]))
  {
    die "Unable to store result" if send_elem($context, $result, -1, 'json');
  }
  elsif (defined $result)
  {
    if ('HASH' eq ref $result)
    {
      my $columns= {};
      $columns= gather_columns($columns, $result);
      my @cols= sort keys %$columns;      
      # No column, no result set
      return 1 if !@cols;
      foreach (@cols)
      {
        die "Unable to send column specifications" if
        $context->row_field("$_", 254, $columns->{$_});
      }
      die "Failed to send row result" if
      send_row($context,\@cols,$result);
      $context->row_send_eof();
    }
    elsif (('ARRAY' eq ref $result) && allref($result,'HASH'))
    {
      send_resultset($context, $result);
    }
    elsif (('ARRAY' eq ref $result) && allref($result,'ARRAY'))
    {
      my @resultset= ();
      my @columns= ();
      my $idx;
      for ($idx=0; $idx < scalar @$result; $idx++)
      {
        my $source= $result->[$idx];
        my %row= ();
          my $col;
        for ($col=0; $col < scalar @$source; $col++)
        {
          $row{$col}= $source->[$col];
        }
        while (scalar @columns < scalar @$source)
        {
          push @columns, scalar @columns;
        }
        push @resultset, \%row;
      }
      send_resultset($context, \@resultset, \@columns);
    }
    elsif ('ARRAY' eq ref $result)
    {
      my @resultset= ();
      my @columns= ();
      my %hash_result= ();
      my $idx;
      for ($idx=0; $idx < scalar @$result; $idx++)
      {
        $hash_result{$idx}= $result->[$idx];
        push @columns, $idx;
      }
      push @resultset, \%hash_result;
      send_resultset($context, \@resultset, \@columns);
    }    
    elsif ($context->is_function())
    {
      die "Unable to store result" if
      $context->store_string(-1, "$result");
    }
  }
  elsif ($context->is_function())
  {
    die "Unable to store result" if
    $context->store_null(-1);
  }
  
  return 1;
}


# The text of an error which is an object
sub error_text
{
  my ($error)= @_;
  my $text= eval { "$error" };
  return defined $text && length $text ? $text : 'an error without a text';
}


sub test_dbd_mysql()
{
  return eval 'require DBD::MariaDB;1';
}

1;
__END__
# Below is stub documentation for your module. You'd better edit it!

=head1 NAME

MySQLUDF - Perl extension for blah blah blah

=head1 SYNOPSIS

  use MySQLUDF;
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
 

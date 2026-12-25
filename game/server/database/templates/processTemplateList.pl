use strict;
use warnings;

my $postgres = @ARGV && $ARGV[0] eq '--postgresql';
shift if $postgres;

# Validate the entire list before emitting SQL. The build publishes the
# result atomically and the loader checks the count again before committing.
my @templates;
while (<>)
{
    s/[\r\n]+$//;
    my ($id, $template, @extra) = split(/\t/, $_, -1);
    die "Invalid template at line $.\n" unless defined($template) && !@extra
        && $id =~ /^0x[0-9a-f]{8}$/i && length($template) && length($template) <= 255
        && $template !~ /[\x00-\x1f]/;
    my $signed = unpack("i", pack("I", oct($id)));
    push @templates, [$signed, $template];
}
die "Empty template list\n" unless @templates;

if ($postgres)
{
    print "copy pg_temp.swg_templates (id, name) from stdin;\n";
    for (@templates)
    {
        my ($id, $name) = @$_;
        $name =~ s/\\/\\\\/g;
        print "$id\t$name\n";
    }
    print "\\.\n\\set swg_expected_rows ", scalar(@templates), "\n";
}
else
{
    print "whenever oserror exit failure rollback\nwhenever sqlerror exit failure rollback\n";
    print "set define off feedback off autocommit off\n";
    for (@templates)
    {
        my ($id, $name) = @$_;
        $name =~ s/'/''/g;
        print "insert into object_templates(id,name) select $id,'$name' from dual ",
              "where not exists (select 1 from object_templates where id=$id and name='$name');\n";
    }
    print "exit success commit\n";
}
close(STDOUT) or die "Cannot write template list: $!\n";

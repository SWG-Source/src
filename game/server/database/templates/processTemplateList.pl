use strict;
use warnings;

my $postgres = @ARGV && $ARGV[0] eq '--postgresql';
shift if $postgres;
print $postgres
    ? "truncate table object_templates;\ncopy object_templates (id, name) from stdin;\n"
    : "delete object_templates;\n";

my $rows = 0;
while (<>)
{
    s/[\r\n]+$//;
    my ($id, $template) = split(/\t/);
    die "Invalid template CRC at line $.\n" unless defined($template) && $id =~ /^0x[0-9a-f]{8}$/i;
    my $signed = unpack("i", pack("I", oct($id)));
    if ($postgres)
    {
        $template =~ s/\\/\\\\/g;
        print "$signed\t$template\n";
    }
    else
    {
        $template =~ s/'/''/g;
        print "insert into object_templates values ($signed,'$template');\n";
    }
    ++$rows;
}

die "Empty template list\n" if $postgres && !$rows;
print $postgres ? "\\.\n" : "exit;\n";

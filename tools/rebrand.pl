#!/usr/bin/perl
# LinOS rebrand: replace the product name "LiberNT" with "LinOS" in user-visible strings only.
# Keeps INF string tokens (%LiberNT%), registry paths (\LiberNT), identifiers (LiberNTUpdate), URLs (/LiberNT) and lowercase names.
use strict; use warnings;
my $mode = shift; # rc | c | inf
my $tok = qr/(?<![\\\/\w.\-%])LiberNT(?![\w\\\/%])/;
sub fix { my $s = shift; $s =~ s/$tok/LinOS/g; $s }
for my $f (@ARGV) {
    open my $in, '<:raw', $f or next; local $/; my $t = <$in>; close $in;
    my $o = $t;
    if ($mode eq 'c') {
        # only inside string literals; skip debug-print lines
        my @l = split /(?<=\n)/, $t;
        for (@l) { next if /DPRINT|DbgPrint|KdPrint|\b(ERR|WARN|TRACE|FIXME)\(/; s{("(?:[^"\\\n]|\\.)*")}{fix($1)}ge; }
        $t = join '', @l;
    } elsif ($mode eq 'inf') {
        my @l = split /(?<=\n)/, $t;
        for (@l) { next if /^\s*;/; s{("(?:[^"\n])*")}{fix($1)}ge; s/^(\s*\w+\s*=\s*)(?!")(.*)$/$1.fix($2)/e; }
        $t = join '', @l;
    } else { # rc/mc: whole file except comment lines
        my @l = split /(?<=\n)/, $t;
        for (@l) { next if /^\s*(\/\/|\/\*|\*|;)/; $_ = fix($_); }
        $t = join '', @l;
    }
    if ($t ne $o) { open my $out, '>:raw', $f or die; print $out $t; close $out; print "$f\n"; }
}

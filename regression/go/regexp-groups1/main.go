package main

import (
	"cprover"
	"regexp"
)

// The automaton's step finds the group of a rune through a decision
// diagram over its bits (go_alphabett::group_of in src/go/go_builtins.cpp).
// For every code point, the automaton of \p{Greek} agrees with the ranges
// of unicode.Greek (as Go 1.27 defines them).
var ranges = [...][2]rune{
	{880, 883},
	{885, 887},
	{890, 893},
	{895, 895},
	{900, 900},
	{902, 902},
	{904, 904},
	{905, 906},
	{908, 908},
	{910, 910},
	{911, 929},
	{931, 993},
	{1008, 1023},
	{7462, 7466},
	{7517, 7521},
	{7526, 7530},
	{7615, 7615},
	{7936, 7936},
	{7937, 7957},
	{7960, 7965},
	{7968, 8005},
	{8008, 8013},
	{8016, 8023},
	{8025, 8025},
	{8027, 8027},
	{8029, 8029},
	{8031, 8031},
	{8032, 8061},
	{8064, 8116},
	{8118, 8132},
	{8134, 8147},
	{8150, 8155},
	{8157, 8175},
	{8178, 8180},
	{8182, 8190},
	{8486, 8486},
	{43877, 43877},
	{65856, 65934},
	{65952, 65952},
	{119296, 119296},
	{119297, 119365},
}

var re = regexp.MustCompile("^\\p{Greek}$")

func main() {
	r := cprover.Nondet[rune]()
	cprover.Assume(0 <= r && r <= 0x10FFFF && (r < 0xD800 || r > 0xDFFF))
	in := false
	for _, x := range ranges {
		in = in || (x[0] <= r && r <= x[1])
	}
	cprover.Assert(re.MatchString(string(r)) == in, "automaton agrees with the table")
}

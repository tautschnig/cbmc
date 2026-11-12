package main

import (
	"cprover"
	"fmt"
	"regexp"
)

// With the automata: patterns that are not constants but known to the
// helper (src/go/helper/regexp_known.go), as Masterminds/semver and
// blackfriday build them: fmt.Sprintf and concatenations of constants and
// of string variables that are never assigned; replacements that are
// []byte literals of constants.
const cvRegex string = `v?([0-9]+)(\.[0-9]+)?`

var constraintRegex *regexp.Regexp

func init() {
	ops := `=|!=|>|<`
	constraintRegex = regexp.MustCompile(fmt.Sprintf(`^\s*(%s)\s*(%s)\s*$`, ops, cvRegex))
}

var (
	urlRe    = `[a-z]+`
	anchorRe = regexp.MustCompile(`^<a href="` + urlRe + `">`)
)

var tag = regexp.MustCompile(`<[a-z]+>`)

var versionRegex = regexp.MustCompile("^" + fmt.Sprintf("v%d", 1) + "$")

func main() {
	var b [4]byte
	for i := range b {
		b[i] = cprover.Nondet[byte]()
	}
	s := string(b[:])
	m := constraintRegex.FindStringSubmatch(s)
	cprover.Assert(m == nil, "no constraint")
	cprover.Assert(!anchorRe.MatchString(s), "no anchor")
	cprover.Assert(versionRegex.MatchString("v1"), "v1")
	cprover.Assert(!versionRegex.MatchString(s), "no version")
	src := []byte("a<b>c")
	cprover.Assert(string(tag.ReplaceAll(src, []byte{})) == "ac", "empty")
	cprover.Assert(string(tag.ReplaceAll(src, []byte{'[', '$', '0', ']'})) ==
		"a[<b>]c", "template literal")
	bang := "0!"
	cprover.Assert(tag.ReplaceAllString("<x>", "$"+bang) == "<x>!",
		"known template")
}

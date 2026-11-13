package main

import (
	"cprover"
	"regexp"
)

// The pattern of blackfriday's htmlTagRe (html.go): the deterministic
// automaton of the reversed pattern, which finds where a match starts, has
// more than 256 states, so that its nondeterministic automaton runs
// backwards instead (src/go/helper/regexp_dfa.go, findTexts).
const (
	htmlTag = "(?:" + openTag + "|" + closeTag + "|" + htmlComment + "|" +
		processingInstruction + "|" + declaration + "|" + cdata + ")"
	closeTag              = "</" + tagName + "\\s*[>]"
	openTag               = "<" + tagName + attribute + "*" + "\\s*/?>"
	attribute             = "(?:" + "\\s+" + attributeName + attributeValueSpec + "?)"
	attributeValue        = "(?:" + unquotedValue + "|" + singleQuotedValue + "|" + doubleQuotedValue + ")"
	attributeValueSpec    = "(?:" + "\\s*=" + "\\s*" + attributeValue + ")"
	attributeName         = "[a-zA-Z_:][a-zA-Z0-9:._-]*"
	cdata                 = "<!\\[CDATA\\[[\\s\\S]*?\\]\\]>"
	declaration           = "<![A-Z]+" + "\\s+[^>]*>"
	doubleQuotedValue     = "\"[^\"]*\""
	htmlComment           = "<!---->|<!--(?:-?[^>-])(?:-?[^-])*-->"
	processingInstruction = "[<][?].*?[?][>]"
	singleQuotedValue     = "'[^']*'"
	tagName               = "[A-Za-z][A-Za-z0-9-]*"
	unquotedValue         = "[^\"'=<>`\\x00-\\x20]+"
)

var htmlTagRe = regexp.MustCompile("(?i)^" + htmlTag)

func main() {
	cprover.Assert(string(htmlTagRe.ReplaceAll([]byte("<b>x"), []byte{})) == "x", "tag removed")
	cprover.Assert(htmlTagRe.FindString("<a href='u'>t") == "<a href='u'>", "with attribute")
	var b [4]byte
	for i := range b {
		b[i] = cprover.Nondet[byte]()
	}
	loc := htmlTagRe.FindIndex(b[:])
	if loc != nil {
		cprover.Assert(loc[0] == 0 && b[0] == '<' && b[loc[1]-1] == '>', "a tag at the start")
	}
	cprover.Assert(loc == nil, "no tag")
}

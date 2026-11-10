// Matches of regular expressions with constant patterns as SMT-LIB
// regular-expression membership (str.in_re), for SMT back ends with a
// theory of strings (flag -smt-regexp). The model of package regexp (its
// source) is exact, but its machine is costly to execute symbolically, and
// its formula is hard for SMT solvers. For a call X.MatchString(s) whose
// receiver X is known to be regexp.MustCompile(P) with a constant P, the
// helper translates the syntax tree of P (as regexp parses it) into an
// SMT-LIB RegLan term L whose strings are those that contain a match of
// P, and replaces the call by rt.RegexpMatchString(L, s), which the
// converter lowers to (str.in_re s' L) on the code points s' of s
// (go_convertert::convert_regexp_match).
//
// The translation is exact for subjects whose runes are SMT-LIB code
// points, the runes from maxCodePoint on mapped to maxCodePoint. The
// converter only uses it for ASCII subjects of at most 64 bytes (see
// rt.RegexpCodePoints); for other subjects the result is arbitrary, an
// over-approximation.

package main

import (
	"fmt"
	"go/ast"
	"go/constant"
	"go/token"
	"go/types"
	"regexp"
	"regexp/syntax"
	"strings"
	"unicode"
)

// regexpOps records, for flag -smt-regexp, the variables whose value is
// always regexp.MustCompile(P) for a constant P: those declared with that
// initialiser that are never assigned and whose address is never taken.
type regexpOps struct {
	patterns map[*types.Var]string
	dfa      bool // -regexp-dfa: as automata (regexp_dfa.go)
}

// mustCompilePattern returns P if x is a call regexp.MustCompile(P) with a
// constant P that compiles.
func mustCompilePattern(info *types.Info, x ast.Expr) (string, bool) {
	c, ok := ast.Unparen(x).(*ast.CallExpr)
	if !ok || len(c.Args) != 1 || c.Ellipsis.IsValid() {
		return "", false
	}
	sel, ok := ast.Unparen(c.Fun).(*ast.SelectorExpr)
	if !ok {
		return "", false
	}
	f, ok := info.Uses[sel.Sel].(*types.Func)
	if !ok || f.Pkg() == nil || f.Pkg().Path() != "regexp" ||
		f.Name() != "MustCompile" {
		return "", false
	}
	tv, ok := info.Types[c.Args[0]]
	if !ok || tv.Value == nil || tv.Value.Kind() != constant.String {
		return "", false
	}
	p := constant.StringVal(tv.Value)
	if _, err := regexp.Compile(p); err != nil {
		return "", false // MustCompile panics, which the model shows
	}
	return p, true
}

// newRegexpOps finds the variables of files (see regexpOps).
func newRegexpOps(info *types.Info, files []*ast.File) *regexpOps {
	r := &regexpOps{patterns: map[*types.Var]string{}}
	disqualified := map[*types.Var]bool{}
	define := func(id *ast.Ident, value ast.Expr) {
		v, ok := info.Defs[id].(*types.Var)
		if !ok {
			return
		}
		if p, ok := mustCompilePattern(info, value); ok {
			r.patterns[v] = p
		}
	}
	use := func(x ast.Expr) {
		if id, ok := ast.Unparen(x).(*ast.Ident); ok {
			if v, ok := info.Uses[id].(*types.Var); ok {
				disqualified[v] = true
			}
		}
	}
	for _, f := range files {
		ast.Inspect(f, func(n ast.Node) bool {
			switch n := n.(type) {
			case *ast.ValueSpec:
				if len(n.Names) == len(n.Values) {
					for i, id := range n.Names {
						define(id, n.Values[i])
					}
				}
			case *ast.AssignStmt:
				for i, lhs := range n.Lhs {
					id, ok := lhs.(*ast.Ident)
					if ok && n.Tok == token.DEFINE && info.Defs[id] != nil {
						if len(n.Lhs) == len(n.Rhs) {
							define(id, n.Rhs[i])
						}
						continue
					}
					use(lhs)
				}
			case *ast.IncDecStmt:
				use(n.X)
			case *ast.RangeStmt:
				if n.Tok == token.ASSIGN {
					if n.Key != nil {
						use(n.Key)
					}
					if n.Value != nil {
						use(n.Value)
					}
				}
			case *ast.UnaryExpr:
				if n.Op == token.AND {
					use(n.X)
				}
			}
			return true
		})
	}
	for v := range r.patterns {
		// Exported package-level variables may be assigned elsewhere.
		if disqualified[v] || (v.Exported() && v.Parent() == v.Pkg().Scope()) {
			delete(r.patterns, v)
		}
	}
	return r
}

// receiverPattern returns P if the receiver x always is
// regexp.MustCompile(P) (see regexpOps).
func (r *regexpOps) receiverPattern(info *types.Info, x ast.Expr) (string,
	bool) {
	if p, ok := mustCompilePattern(info, x); ok {
		return p, true
	}
	id, ok := ast.Unparen(x).(*ast.Ident)
	if !ok {
		return "", false
	}
	v, ok := info.Uses[id].(*types.Var)
	if !ok {
		return "", false
	}
	p, ok := r.patterns[v]
	return p, ok
}

// regexpMatchCall rewrites a call X.MatchString(s) (see regexpOps) into a
// call rt.RegexpMatchString(L, s), L being the RegLan term (see
// regLanSearch), if the pattern translates.
func (e *encoder) regexpMatchCall(c *ast.CallExpr, out map[string]any) {
	if e.regexps == nil || len(c.Args) != 1 || e.inLibraryModel(c.Pos()) {
		return
	}
	sel, ok := ast.Unparen(c.Fun).(*ast.SelectorExpr)
	if !ok {
		return
	}
	f, ok := e.info.Uses[sel.Sel].(*types.Func)
	if !ok || f.Pkg() == nil || f.Pkg().Path() != "regexp" ||
		f.Name() != "MatchString" || !isMethod(f) {
		return
	}
	pattern, ok := e.regexps.receiverPattern(e.info, sel.X)
	if !ok {
		return
	}
	var term, name string
	if e.regexps.dfa {
		d, ok := searchDFA(pattern)
		if !ok {
			return
		}
		term, name = encodeDFA(d), "RegexpMatchDFA"
	} else {
		if term, ok = regLanSearch(pattern); !ok {
			return
		}
		name = "RegexpMatchString"
	}
	rt, err := e.loader.runtime()
	if err != nil {
		return
	}
	match, _ := rt.Scope().Lookup(name).(*types.Func)
	if match == nil {
		return
	}
	pos := out["_p"]
	var sb []int
	for _, b := range []byte(term) {
		sb = append(sb, int(b))
	}
	out["Fun"] = map[string]any{"_k": "Ident", "_p": pos, "Name": match.Name(),
		"_obj": e.objID(match), "_t": e.typ(match.Type())}
	lit := map[string]any{"_k": "BasicLit", "_p": pos,
		"_t": e.typ(types.Typ[types.String]), "_cv": fmt.Sprintf("%q", term),
		"_cvk": "string", "_sb": sb}
	out["Args"] = append([]any{lit}, out["Args"].([]any)...)
}

// regLanSearch returns the SMT-LIB RegLan term of the strings that contain
// a match of pattern (regexp.MatchString), for ASCII strings (see the
// comment at the top of the file), if the translation supports the
// pattern's operators: empty-width assertions only as beginning and end of
// text at the start and end of the pattern or of its alternatives.
func regLanSearch(pattern string) (string, bool) {
	re, err := syntax.Parse(pattern, syntax.Perl)
	if err != nil {
		return "", false
	}
	re = re.Simplify()
	for re.Op == syntax.OpCapture {
		re = re.Sub[0]
	}
	var alternatives []*syntax.Regexp
	if re.Op == syntax.OpAlternate {
		alternatives = re.Sub
	} else {
		alternatives = []*syntax.Regexp{re}
	}
	var terms []string
	for _, alt := range alternatives {
		t, ok := searchAlternative(alt)
		if !ok {
			return "", false
		}
		terms = append(terms, t)
	}
	return union(terms), true
}

// searchAlternative translates an alternative of the pattern: an optional
// beginning of text, a body without empty-width assertions, and an
// optional end of text.
func searchAlternative(re *syntax.Regexp) (string, bool) {
	for re.Op == syntax.OpCapture {
		re = re.Sub[0]
	}
	var parts []*syntax.Regexp
	if re.Op == syntax.OpConcat {
		parts = re.Sub
	} else {
		parts = []*syntax.Regexp{re}
	}
	begin := len(parts) > 0 && parts[0].Op == syntax.OpBeginText
	if begin {
		parts = parts[1:]
	}
	end := len(parts) > 0 && parts[len(parts)-1].Op == syntax.OpEndText
	if end {
		parts = parts[:len(parts)-1]
	}
	var terms []string
	if !begin {
		terms = append(terms, "re.all")
	}
	for _, p := range parts {
		t, ok := regLan(p)
		if !ok {
			return "", false
		}
		terms = append(terms, t)
	}
	if !end {
		terms = append(terms, "re.all")
	}
	return concat(terms), true
}

// maxCodePoint is SMT-LIB's largest code point (Unicode planes 0 to 2).
// The converter maps the runes from maxCodePoint to unicode.MaxRune to
// maxCodePoint, so a pattern must not distinguish those runes.
const maxCodePoint = 0x2ffff

// regLan translates re, which must not contain empty-width assertions, for
// subjects whose runes (as regexp decodes them, invalid UTF-8 as U+FFFD)
// are code points, those above maxCodePoint mapped to it.
func regLan(re *syntax.Regexp) (string, bool) {
	switch re.Op {
	case syntax.OpNoMatch:
		return "re.none", true
	case syntax.OpEmptyMatch:
		return `(str.to_re "")`, true
	case syntax.OpLiteral:
		if re.Flags&syntax.FoldCase == 0 {
			for _, r := range re.Rune {
				if r >= maxCodePoint {
					return "", false
				}
			}
			return "(str.to_re " + smtString(string(re.Rune)) + ")", true
		}
		var terms []string
		for _, r := range re.Rune {
			t, ok := foldedRune(r)
			if !ok {
				return "", false
			}
			terms = append(terms, t)
		}
		return concat(terms), true
	case syntax.OpCharClass:
		return charClass(re.Rune)
	case syntax.OpAnyCharNotNL:
		return charClass([]rune{0, '\n' - 1, '\n' + 1, unicode.MaxRune})
	case syntax.OpAnyChar:
		return "re.allchar", true
	case syntax.OpCapture:
		return regLan(re.Sub[0])
	case syntax.OpStar, syntax.OpPlus, syntax.OpQuest:
		sub, ok := regLan(re.Sub[0])
		if !ok {
			return "", false
		}
		op := map[syntax.Op]string{syntax.OpStar: "re.*",
			syntax.OpPlus: "re.+", syntax.OpQuest: "re.opt"}[re.Op]
		return "(" + op + " " + sub + ")", true
	case syntax.OpRepeat:
		sub, ok := regLan(re.Sub[0])
		if !ok {
			return "", false
		}
		if re.Max < 0 {
			return concat([]string{
				fmt.Sprintf("((_ re.loop %d %d) %s)", re.Min, re.Min, sub),
				"(re.* " + sub + ")"}), true
		}
		return fmt.Sprintf("((_ re.loop %d %d) %s)", re.Min, re.Max, sub), true
	case syntax.OpConcat, syntax.OpAlternate:
		var terms []string
		for _, s := range re.Sub {
			t, ok := regLan(s)
			if !ok {
				return "", false
			}
			terms = append(terms, t)
		}
		if re.Op == syntax.OpConcat {
			return concat(terms), true
		}
		return union(terms), true
	}
	// Empty-width assertions: begin or end of line or text, word
	// boundaries.
	return "", false
}

// charClass translates the rune ranges of a class (lo, hi pairs), if it
// contains all or none of the runes from maxCodePoint on (which the
// subject shows as maxCodePoint).
func charClass(ranges []rune) (string, bool) {
	var terms []string
	high := rune(0) // the number of the class's runes from maxCodePoint on
	for i := 0; i+1 < len(ranges); i += 2 {
		lo, hi := ranges[i], ranges[i+1]
		if hi >= maxCodePoint {
			high += hi - max(lo, maxCodePoint) + 1
		}
		if hi = min(hi, maxCodePoint-1); lo <= hi {
			terms = append(terms, charRange(lo, hi))
		}
	}
	switch high {
	case 0:
	case unicode.MaxRune - maxCodePoint + 1:
		terms = append(terms, charRange(maxCodePoint, maxCodePoint))
	default:
		return "", false
	}
	return union(terms), true
}

// foldedRune is the union of the runes that r matches under case folding
// (regexp/syntax: the orbit of unicode.SimpleFold), if they are all below
// maxCodePoint.
func foldedRune(r rune) (string, bool) {
	var terms []string
	f := r
	for {
		if f >= maxCodePoint {
			return "", false
		}
		terms = append(terms, "(str.to_re "+smtString(string(f))+")")
		f = unicode.SimpleFold(f)
		if f == r {
			break
		}
	}
	return union(terms), true
}

func charRange(lo, hi rune) string {
	if lo == hi {
		return "(str.to_re " + smtString(string(lo)) + ")"
	}
	return "(re.range " + smtString(string(lo)) + " " + smtString(string(hi)) +
		")"
}

func concat(terms []string) string {
	switch len(terms) {
	case 0:
		return `(str.to_re "")`
	case 1:
		return terms[0]
	}
	return "(re.++ " + strings.Join(terms, " ") + ")"
}

func union(terms []string) string {
	switch len(terms) {
	case 0:
		return "re.none"
	case 1:
		return terms[0]
	}
	return "(re.union " + strings.Join(terms, " ") + ")"
}

// smtString is the SMT-LIB 2.6 string literal of s, whose runes are code
// points: the printable ASCII characters other than the backslash as such
// (the double quote doubled), the others as \u{X}.
func smtString(s string) string {
	var b strings.Builder
	b.WriteByte('"')
	for _, r := range s {
		switch {
		case r == '"':
			b.WriteString(`""`)
		case r >= 0x20 && r < 0x7f && r != '\\':
			b.WriteRune(r)
		default:
			fmt.Fprintf(&b, `\u{%x}`, r)
		}
	}
	b.WriteByte('"')
	return b.String()
}

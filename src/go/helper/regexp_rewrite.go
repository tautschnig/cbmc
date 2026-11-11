// The calls of package regexp that the helper rewrites into runs of
// automata (flag -regexp-dfa; regexp_dfa.go, regexp_tagged.go).

package main

import (
	"fmt"
	"go/ast"
	"go/constant"
	"go/token"
	"go/types"
	"regexp"
	"strings"
)

// regexpOps records the variables whose value is always
// regexp.MustCompile(P) for a constant P: those declared with that
// initialiser that are never assigned and whose address is never taken.
type regexpOps struct {
	patterns map[*types.Var]string
	inits    map[*types.Var]*ast.CallExpr // their initialisers
	// The initialisers regexp.MustCompile(P) of variables all of whose uses
	// are rewritten (see dropUnused): the variable is then nil.
	dropped map[*ast.CallExpr]bool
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
	r := &regexpOps{patterns: map[*types.Var]string{},
		inits: map[*types.Var]*ast.CallExpr{}, dropped: map[*ast.CallExpr]bool{}}
	disqualified := map[*types.Var]bool{}
	define := func(id *ast.Ident, value ast.Expr) {
		v, ok := info.Defs[id].(*types.Var)
		if !ok {
			return
		}
		if p, ok := mustCompilePattern(info, value); ok {
			r.patterns[v] = p
			r.inits[v] = ast.Unparen(value).(*ast.CallExpr)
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

// regexpRewrite is a call that regexpCall rewrites: the runtime's
// intrinsic that replaces it, the constant texts it passes first, the
// index of the first of the call's arguments that it passes then (the
// subject, and the others that follow it), and the variable that is the
// receiver (if any).
type regexpRewrite struct {
	intrinsic string
	texts     []string
	subject   int
	only      int // if not 0, the number of the call's arguments passed
	receiver  *types.Var
}

// rewriteOf returns how c is rewritten, if it is: the methods
// MatchString, Match, ReplaceAllString, ReplaceAll and those of
// findIntrinsics and taggedIntrinsics of receivers X that are always
// regexp.MustCompile(P) for a constant P (see regexpOps), and the
// functions regexp.MatchString(P, s) and regexp.Match(P, b), if the
// pattern has automata within the bounds.
func (e *encoder) rewriteOf(c *ast.CallExpr) (regexpRewrite, bool) {
	r := e.regexps
	if r == nil || c.Ellipsis.IsValid() || e.inLibraryModel(c.Pos()) {
		return regexpRewrite{}, false
	}
	sel, ok := ast.Unparen(c.Fun).(*ast.SelectorExpr)
	if !ok {
		return regexpRewrite{}, false
	}
	f, ok := e.info.Uses[sel.Sel].(*types.Func)
	if !ok || f.Pkg() == nil || f.Pkg().Path() != "regexp" {
		return regexpRewrite{}, false
	}
	var pattern string
	var rw regexpRewrite
	if isMethod(f) {
		if len(c.Args) == 0 {
			return regexpRewrite{}, false
		}
		if pattern, ok = r.receiverPattern(e.info, sel.X); !ok {
			return regexpRewrite{}, false
		}
		if id, ok := ast.Unparen(sel.X).(*ast.Ident); ok {
			rw.receiver, _ = e.info.Uses[id].(*types.Var)
		}
	} else {
		if len(c.Args) != 2 {
			return regexpRewrite{}, false
		}
		tv, ok := e.info.Types[c.Args[0]]
		if !ok || tv.Value == nil || tv.Value.Kind() != constant.String {
			return regexpRewrite{}, false
		}
		pattern = constant.StringVal(tv.Value)
		if _, err := regexp.Compile(pattern); err != nil {
			return regexpRewrite{}, false // the error is the model's
		}
		rw.subject = 1
	}
	method := isMethod(f)
	switch {
	case method && (f.Name() == "MatchString" || f.Name() == "Match"),
		!method && (f.Name() == "MatchString" || f.Name() == "Match"):
		d, ok := searchDFA(pattern)
		if !ok {
			return regexpRewrite{}, false
		}
		rw.intrinsic, rw.texts = "RegexpMatchDFA", []string{encodeDFA(d)}
		if !method {
			rw.intrinsic = "RegexpMatchDFAErr"
		}
	case method && (f.Name() == "ReplaceAllString" || f.Name() == "ReplaceAll"):
		// regexp expands $ in the replacement: known only if it is constant
		// (a string constant, or a conversion of one to []byte).
		template, ok := constantText(e.info, c.Args[1])
		if !ok {
			return regexpRewrite{}, false
		}
		bytes := f.Name() == "ReplaceAll"
		if !strings.Contains(template, "$") {
			forward, backward, ok := findDFAs(pattern)
			if !ok {
				return regexpRewrite{}, false
			}
			rw.intrinsic = "RegexpReplaceAllDFA"
			if bytes {
				rw.intrinsic = "RegexpReplaceAllBytesDFA"
			}
			rw.texts = []string{encodeDFA(forward), encodeDFA(backward)}
			break
		}
		d, ok := taggedDFA(pattern)
		if !ok {
			return regexpRewrite{}, false
		}
		pieces := templatePieces(regexp.MustCompile(pattern), template)
		rw.intrinsic = "RegexpReplaceAllTemplateDFA"
		if bytes {
			rw.intrinsic = "RegexpReplaceAllTemplateBytesDFA"
		}
		rw.texts = []string{encodeTagged(d), encodeTemplate(pieces)}
		// The template is in the texts; only the source remains.
		rw.only = 1
	case method && taggedIntrinsics[f.Name()] != "":
		d, ok := taggedDFA(pattern)
		if !ok {
			return regexpRewrite{}, false
		}
		rw.intrinsic = taggedIntrinsics[f.Name()]
		rw.texts = []string{encodeTagged(d)}
	case method && findIntrinsics[f.Name()] != "":
		if f.Name() == "Split" && pattern == "" {
			return regexpRewrite{}, false // Split's special case
		}
		forward, backward, ok := findDFAs(pattern)
		if !ok {
			return regexpRewrite{}, false
		}
		rw.intrinsic = findIntrinsics[f.Name()]
		rw.texts = []string{encodeDFA(forward), encodeDFA(backward)}
	default:
		return regexpRewrite{}, false
	}
	return rw, true
}

// findIntrinsics is, by method of *regexp.Regexp, the intrinsic that runs
// the automata of findDFAs for it.
var findIntrinsics = map[string]string{
	"FindStringIndex":         "RegexpFindIndexDFA",
	"FindIndex":               "RegexpFindIndexDFA",
	"FindString":              "RegexpFindStringDFA",
	"Find":                    "RegexpFindBytesDFA",
	"FindAllStringIndex":      "RegexpFindAllIndexDFA",
	"FindAllIndex":            "RegexpFindAllIndexDFA",
	"FindAllString":           "RegexpFindAllStringDFA",
	"FindAll":                 "RegexpFindAllBytesDFA",
	"ReplaceAllLiteralString": "RegexpReplaceAllDFA",
	"ReplaceAllLiteral":       "RegexpReplaceAllBytesDFA",
	"ReplaceAllStringFunc":    "RegexpReplaceAllFuncDFA",
	"ReplaceAllFunc":          "RegexpReplaceAllFuncDFA",
	"Split":                   "RegexpSplitDFA",
}

// taggedIntrinsics is, by method of *regexp.Regexp, the intrinsic that
// runs the tagged automaton of taggedDFA for it.
var taggedIntrinsics = map[string]string{
	"FindStringSubmatchIndex":    "RegexpSubmatchIndexDFA",
	"FindSubmatchIndex":          "RegexpSubmatchIndexDFA",
	"FindStringSubmatch":         "RegexpSubmatchStringDFA",
	"FindAllStringSubmatchIndex": "RegexpFindAllSubmatchIndexDFA",
	"FindAllSubmatchIndex":       "RegexpFindAllSubmatchIndexDFA",
	"FindAllStringSubmatch":      "RegexpFindAllSubmatchStringDFA",
	"FindSubmatch":               "RegexpSubmatchBytesDFA",
	"FindAllSubmatch":            "RegexpFindAllSubmatchBytesDFA",
}

// constantText is the value of x if it is a string constant or a
// conversion of one to []byte.
func constantText(info *types.Info, x ast.Expr) (string, bool) {
	if c, ok := ast.Unparen(x).(*ast.CallExpr); ok && len(c.Args) == 1 {
		if tv, ok := info.Types[c.Fun]; ok && tv.IsType() {
			if _, ok := tv.Type.Underlying().(*types.Slice); ok {
				x = c.Args[0]
			}
		}
	}
	tv, ok := info.Types[x]
	if !ok || tv.Value == nil || tv.Value.Kind() != constant.String {
		return "", false
	}
	return constant.StringVal(tv.Value), true
}

// regexpCall rewrites the call c, encoded as out, if rewriteOf says so:
// into a call of the intrinsic with the texts and the subject.
func (e *encoder) regexpCall(c *ast.CallExpr, out map[string]any) {
	rw, ok := e.rewriteOf(c)
	if !ok {
		return
	}
	rt, err := e.loader.runtime()
	if err != nil {
		return
	}
	intrinsic, _ := rt.Scope().Lookup(rw.intrinsic).(*types.Func)
	if intrinsic == nil {
		return
	}
	pos := out["_p"]
	out["Fun"] = map[string]any{"_k": "Ident", "_p": pos,
		"Name": intrinsic.Name(), "_obj": e.objID(intrinsic),
		"_t": e.typ(intrinsic.Type())}
	var args []any
	for _, text := range rw.texts {
		var sb []int
		for _, b := range []byte(text) {
			sb = append(sb, int(b))
		}
		args = append(args, map[string]any{"_k": "BasicLit", "_p": pos,
			"_t": e.typ(types.Typ[types.String]), "_cv": fmt.Sprintf("%q", text),
			"_cvk": "string", "_sb": sb})
	}
	rest := out["Args"].([]any)[rw.subject:]
	if rw.only > 0 {
		rest = rest[:rw.only]
	}
	out["Args"] = append(args, rest...)
}

// dropUnusedRegexps records the initialisers regexp.MustCompile(P) of the
// variables of regexpOps all of whose uses are receivers of rewritten
// calls (see rewriteOf): with a constant P that compiles, MustCompile has
// no effect other than its result, so the variable can be nil instead,
// which saves executing regexp's compiler symbolically.
func (e *encoder) dropUnusedRegexps(files []*ast.File) {
	r := e.regexps
	uses := map[*types.Var]int{}
	rewritten := map[*types.Var]int{}
	for _, f := range files {
		ast.Inspect(f, func(n ast.Node) bool {
			switch n := n.(type) {
			case *ast.Ident:
				if v, ok := e.info.Uses[n].(*types.Var); ok {
					uses[v]++
				}
			case *ast.CallExpr:
				if rw, ok := e.rewriteOf(n); ok && rw.receiver != nil {
					rewritten[rw.receiver]++
				}
			}
			return true
		})
	}
	for v, init := range r.inits {
		if _, ok := r.patterns[v]; ok && uses[v] == rewritten[v] {
			r.dropped[init] = true
		}
	}
}

// droppedRegexp encodes a dropped initialiser (see dropUnusedRegexps) as
// nil.
func (e *encoder) droppedRegexp(c *ast.CallExpr) any {
	out := map[string]any{"_k": "Ident", "Name": "nil",
		"_obj": e.objID(types.Universe.Lookup("nil"))}
	if p := e.fset.Position(c.Pos()); p.IsValid() {
		out["_p"] = []int{e.fileIdx[p.Filename], p.Line, p.Column}
	}
	return out
}

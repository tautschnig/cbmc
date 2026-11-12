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

// regexpOps records the variables whose value is always nil or
// regexp.MustCompile(P), for one pattern P that the helper knows (see
// knownStrings): those declared with that
// initialiser or without one, all of whose assignments assign that, and
// whose address is never taken.
type regexpOps struct {
	patterns map[*types.Var]string
	inits    map[*types.Var][]*ast.CallExpr // the calls they are assigned
	// The variables that may be nil where they are used: those at package
	// level (an initialiser may use them before theirs runs, through a
	// call that go/types does not order by, e.g., of an interface's
	// method) and those not declared with regexp.MustCompile(P). Their
	// rewritten calls check them (see regexpCall).
	guarded map[*types.Var]bool
	// The calls regexp.MustCompile(P) assigned to variables all of whose
	// uses are rewritten (see dropUnusedRegexps): the variable is then
	// new(regexp.Regexp) instead, which is not nil.
	dropped map[*ast.CallExpr]bool
	// The left-hand sides of the assignments of those calls, which are not
	// uses (see dropUnusedRegexps).
	targets map[*ast.Ident]bool
	known   *knownStrings
}

// mustCompilePattern returns P if x is a call regexp.MustCompile(P) with a
// known P (see knownStrings) that compiles.
func (r *regexpOps) mustCompilePattern(info *types.Info, x ast.Expr) (string,
	bool) {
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
	p, ok := r.known.value(c.Args[0])
	if !ok {
		return "", false
	}
	if _, err := regexp.Compile(p); err != nil {
		return "", false // MustCompile panics, which the model shows
	}
	return p, true
}

// newRegexpOps finds the variables of files (see regexpOps).
func newRegexpOps(info *types.Info, files []*ast.File) *regexpOps {
	r := &regexpOps{patterns: map[*types.Var]string{},
		inits: map[*types.Var][]*ast.CallExpr{}, guarded: map[*types.Var]bool{},
		dropped: map[*ast.CallExpr]bool{}, targets: map[*ast.Ident]bool{},
		known: newKnownStrings(info, files)}
	disqualified := map[*types.Var]bool{}
	declared := map[*types.Var]bool{}    // by a var declaration or :=
	initialised := map[*types.Var]bool{} // with regexp.MustCompile(P)
	// assign records that v is assigned value (in its declaration if
	// define).
	assign := func(v *types.Var, value ast.Expr, define bool) {
		p, ok := r.mustCompilePattern(info, value)
		if q, seen := r.patterns[v]; !ok || (seen && q != p) {
			disqualified[v] = true
			return
		}
		r.patterns[v] = p
		r.inits[v] = append(r.inits[v], ast.Unparen(value).(*ast.CallExpr))
		initialised[v] = initialised[v] || define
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
				for i, id := range n.Names {
					v, ok := info.Defs[id].(*types.Var)
					if !ok {
						continue
					}
					switch {
					case len(n.Values) == 0:
						declared[v] = true // nil, unless assigned
					case len(n.Values) == len(n.Names):
						declared[v] = true
						assign(v, n.Values[i], true)
					}
				}
			case *ast.AssignStmt:
				for i, lhs := range n.Lhs {
					id, ok := lhs.(*ast.Ident)
					if !ok || (n.Tok != token.ASSIGN && n.Tok != token.DEFINE) ||
						len(n.Lhs) != len(n.Rhs) {
						use(lhs)
						continue
					}
					if v, ok := info.Defs[id].(*types.Var); ok {
						declared[v] = true
						assign(v, n.Rhs[i], true)
					} else if v, ok := info.Uses[id].(*types.Var); ok {
						assign(v, n.Rhs[i], false)
						r.targets[id] = true
					}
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
		// files are those of all packages from source (see loader.addFile),
		// which are the only ones that can assign the variables of those
		// packages: the others (from export data) are of the standard
		// library. Parameters and results are assigned by calls.
		packageLevel := v.Parent() == v.Pkg().Scope()
		if disqualified[v] || !declared[v] {
			delete(r.patterns, v)
			delete(r.inits, v)
			continue
		}
		r.guarded[v] = packageLevel || !initialised[v]
	}
	return r
}

// receiverPattern returns P if the receiver x always is
// regexp.MustCompile(P) (see regexpOps).
func (r *regexpOps) receiverPattern(info *types.Info, x ast.Expr) (string,
	bool) {
	if p, ok := r.mustCompilePattern(info, x); ok {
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
	guarded   bool // whether the receiver may be nil (see regexpOps)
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
			rw.guarded = r.guarded[rw.receiver]
		}
	} else {
		if len(c.Args) != 2 {
			return regexpRewrite{}, false
		}
		if pattern, ok = r.known.value(c.Args[0]); !ok {
			return regexpRewrite{}, false
		}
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
		// regexp expands $ in the replacement: known only if the helper
		// knows the replacement (see knownText).
		template, ok := r.knownText(e.info, c.Args[1])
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

// knownText is the value of x if it is a string that the helper knows
// (see knownStrings), a conversion of one to []byte, or a []byte literal
// whose elements are constants (in order, without indices).
func (r *regexpOps) knownText(info *types.Info, x ast.Expr) (string, bool) {
	x = ast.Unparen(x)
	if c, ok := x.(*ast.CallExpr); ok && len(c.Args) == 1 {
		if tv, ok := info.Types[c.Fun]; ok && tv.IsType() {
			if _, ok := tv.Type.Underlying().(*types.Slice); ok {
				x = c.Args[0]
				if !isStringType(info.Types[x].Type) {
					return "", false // e.g., []byte(runes)
				}
			}
		}
	}
	lit, ok := x.(*ast.CompositeLit)
	if !ok {
		return r.known.value(x)
	}
	slice, ok := info.Types[lit].Type.Underlying().(*types.Slice)
	if !ok {
		return "", false
	}
	if b, ok := slice.Elem().Underlying().(*types.Basic); !ok ||
		b.Kind() != types.Uint8 {
		return "", false
	}
	var text []byte
	for _, elt := range lit.Elts {
		tv := info.Types[elt]
		if _, keyed := elt.(*ast.KeyValueExpr); keyed || tv.Value == nil {
			return "", false
		}
		b, exact := constant.Uint64Val(constant.ToInt(tv.Value))
		if !exact || b > 0xff {
			return "", false
		}
		text = append(text, byte(b))
	}
	return string(text), true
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
	if rw.guarded {
		// The converter evaluates the receiver and panics where the method
		// would for nil (go_convertert::convert_regexp_dfa).
		out["_recv"] = out["Fun"].(map[string]any)["X"]
	}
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

// dropUnusedRegexps records the calls regexp.MustCompile(P) assigned to
// the variables of regexpOps all of whose uses are receivers of rewritten
// calls (see rewriteOf): with a constant P that compiles, MustCompile has
// no effect other than its result, so the variable can be another
// Regexp that is not nil instead, which saves executing regexp's compiler
// symbolically.
func (e *encoder) dropUnusedRegexps(files []*ast.File) {
	r := e.regexps
	uses := map[*types.Var]int{}
	rewritten := map[*types.Var]int{}
	for _, f := range files {
		ast.Inspect(f, func(n ast.Node) bool {
			switch n := n.(type) {
			case *ast.Ident:
				if v, ok := e.info.Uses[n].(*types.Var); ok && !r.targets[n] {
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
	for v, calls := range r.inits {
		if uses[v] == rewritten[v] {
			for _, c := range calls {
				r.dropped[c] = true
			}
		}
	}
}

// droppedRegexp encodes a dropped call (see dropUnusedRegexps) as
// new(regexp.Regexp): rewritten calls whose receiver may be nil check it.
func (e *encoder) droppedRegexp(c *ast.CallExpr) any {
	pointer := e.info.Types[c].Type
	regexpType := pointer.(*types.Pointer).Elem()
	out := map[string]any{"_k": "CallExpr", "_t": e.typ(pointer),
		"Fun": map[string]any{"_k": "Ident", "Name": "new",
			"_obj": e.objID(types.Universe.Lookup("new"))},
		"Args": []any{map[string]any{"_k": "Ident", "Name": "Regexp",
			"_obj": e.objID(regexpType.(*types.Named).Obj()),
			"_t":   e.typ(regexpType), "_tx": true}}}
	if p := e.fset.Position(c.Pos()); p.IsValid() {
		pos := []int{e.fileIdx[p.Filename], p.Line, p.Column}
		out["_p"] = pos
		out["Fun"].(map[string]any)["_p"] = pos
		out["Args"].([]any)[0].(map[string]any)["_p"] = pos
	}
	return out
}

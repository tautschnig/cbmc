// The calls of package regexp that the helper rewrites for flags
// -smt-regexp (regexp_smt.go) and -regexp-dfa (regexp_dfa.go).

package main

import (
	"fmt"
	"go/ast"
	"go/constant"
	"go/types"
	"regexp"
	"strings"
)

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

// rewriteOf returns how c is rewritten, if it is. With -smt-regexp, only
// X.MatchString(s) is (as rt.RegexpMatchString); with -regexp-dfa, the
// methods MatchString, Match and those of findIntrinsics and
// taggedIntrinsics (and ReplaceAllString with $ expansions) of receivers X that are always regexp.MustCompile(P) for a constant P (see
// regexpOps), and the functions regexp.MatchString(P, s) and
// regexp.Match(P, b), if the pattern translates.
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
	if !r.dfa {
		if !method || f.Name() != "MatchString" {
			return regexpRewrite{}, false
		}
		term, ok := regLanSearch(pattern)
		rw.intrinsic, rw.texts = "RegexpMatchString", []string{term}
		return rw, ok
	}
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

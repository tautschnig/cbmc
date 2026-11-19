package main

// Gobra's predicates, fold and unfold, package invariants, termination
// measures of functions, and specifications of functions without a body
// (see gobra.go and item B.5 of doc/architectural/go-verification-
// roadmap.md).
//
// CBMC has no permissions: a predicate pred P(x *T) { acc(x) && x.f > 0 }
// is the Go function func P(x *T) bool { return x.f > 0 } (its acc
// conjuncts dropped, an instance acc(Q(..), p) of a predicate Q being
// Q(..)), and fold P(x) and unfold P(x) are both assertions of P(x): at a
// fold Gobra checks that the body holds, and at an unfold it knows that
// it does, which CBMC checks instead (Gobra's permissions guarantee that
// nobody changed the values in between; CBMC checks the values).

import (
	"fmt"
	"go/ast"
	"go/parser"
	"go/printer"
	"go/token"
	"strings"
)

// predicateConjuncts rewrites the conjuncts of s for CBMC: acc(e, ...) of
// a location is dropped, of a predicate instance (a call) is the call.
func predicateConjuncts(s string) string {
	var kept []string
	for _, conjunct := range splitTop(s, "&&") {
		target, _, isAcc := accTarget(conjunct)
		if !isAcc {
			kept = append(kept, strings.TrimSpace(conjunct))
			continue
		}
		if strings.HasSuffix(target, ")") {
			kept = append(kept, target)
		}
	}
	if len(kept) == 0 {
		return "true"
	}
	return strings.Join(kept, " && ")
}

// parseDeclAt parses the Go declaration text at position pos.
func parseDeclAt(fset *token.FileSet, text string, pos token.Position) (*ast.FuncDecl, error) {
	const prefix = "package p\n"
	lines := pos.Line - 2
	if lines < 0 {
		lines = 0
	}
	src := prefix + strings.Repeat("\n", lines) +
		strings.Repeat(" ", pos.Column-1) + text + "\n"
	f, err := parser.ParseFile(fset, pos.Filename, src, 0)
	if err != nil {
		return nil, err
	}
	if len(f.Decls) != 1 {
		return nil, fmt.Errorf("not a single declaration")
	}
	fn, ok := f.Decls[0].(*ast.FuncDecl)
	if !ok {
		return nil, fmt.Errorf("not a function")
	}
	return fn, nil
}

// predicateDecl returns the Go function of the predicate text ("pred
// P(params) { body }", possibly with a receiver) at pos.
func predicateDecl(fset *token.FileSet, text string, pos token.Position) (*ast.FuncDecl, error) {
	text = strings.TrimSpace(text)
	if !strings.HasPrefix(text, "pred ") {
		return nil, fmt.Errorf("not a predicate")
	}
	// the body: from the first { outside brackets to the last }
	depth, open := 0, -1
	for i := 0; i < len(text) && open < 0; i++ {
		switch text[i] {
		case '(', '[':
			depth++
		case ')', ']':
			depth--
		case '{':
			if depth == 0 {
				open = i
			}
		}
	}
	end := strings.LastIndex(text, "}")
	if open < 0 || end < open {
		return nil, fmt.Errorf("the predicate has no body (abstract " +
			"predicates are not supported yet)")
	}
	body := strings.Join(strings.Fields(text[open+1:end]), " ")
	expr, err := gobraExpr(predicateConjuncts(body), "cprover")
	if err != nil {
		return nil, err
	}
	src := "func " + text[len("pred "):open] + " bool { return " + expr + " }"
	fn, err := parseDeclAt(fset, src, pos)
	if err != nil {
		return nil, fmt.Errorf("the predicate: %v", err)
	}
	return fn, nil
}

// blockPredicates returns the predicates (text and position) of the
// comment /*@ ... @*/ c.
func blockPredicates(fset *token.FileSet, c *ast.Comment) []gobraClause {
	if !strings.HasPrefix(c.Text, "/*@") {
		return nil
	}
	var result []gobraClause
	text := c.Text
	for off := 0; ; {
		p := strings.Index(text[off:], "pred ")
		if p < 0 {
			break
		}
		p += off
		off = p + len("pred ")
		if p > 0 && (isIdentByte(text[p-1]) || text[p-1] == '.') {
			continue
		}
		// to the } that closes the body
		depth, end := 0, -1
		for i := p; i < len(text) && end < 0; i++ {
			switch text[i] {
			case '{':
				depth++
			case '}':
				depth--
				if depth == 0 {
					end = i + 1
				}
			}
		}
		if end < 0 {
			break
		}
		pos := fset.Position(c.Pos())
		before := text[:p]
		if nl := strings.LastIndex(before, "\n"); nl >= 0 {
			pos.Line += strings.Count(before, "\n")
			pos.Column = p - nl
		} else {
			pos.Column += p
		}
		pos.Offset += p
		result = append(result, gobraClause{"pred", text[p:end], pos, c.Pos()})
		off = end
	}
	return result
}

// gobraPredicates returns the Go functions of the predicates of file f
// (in //@ pred lines and /*@ ... @*/ blocks), marking the //@ lines that
// only declare predicates used.
func gobraPredicates(fset *token.FileSet, f *ast.File,
	used map[*ast.CommentGroup]bool) ([]*ast.FuncDecl, []error) {
	var decls []*ast.FuncDecl
	var errs []error
	add := func(c gobraClause) bool {
		fn, err := predicateDecl(fset, c.text, c.pos)
		if err != nil {
			errs = append(errs, fmt.Errorf("%s: %v", c.pos, err))
			return false
		}
		decls = append(decls, fn)
		return true
	}
	for _, group := range f.Comments {
		for _, c := range group.List {
			for _, p := range blockPredicates(fset, c) {
				add(p)
			}
		}
		if !isGobraComment(group) {
			continue
		}
		clauses := gobraClauses(fset, group)
		only := len(clauses) > 0
		for _, c := range clauses {
			only = only && c.keyword == "pred"
		}
		if !only {
			continue
		}
		used[group] = true
		for _, c := range clauses {
			pos := c.pos
			pos.Column -= len("pred ")
			pos.Offset -= len("pred ")
			add(gobraClause{c.keyword, "pred " + c.text, pos, c.at})
		}
	}
	return decls, errs
}

// predicateInstance returns, for the target of fold or unfold (P(x), or
// acc(P(x), p)), the call P(x), which must be of a predicate of the file
// (preds, by name; Gobra's .gobra files are not read).
func predicateInstance(fset *token.FileSet, c gobraClause, text string,
	preds map[string]bool) (ast.Expr, error) {
	text = strings.TrimSpace(text)
	if target, _, isAcc := accTarget(text); isAcc {
		text = target
	}
	e, err := parseAt(fset, text, c.pos)
	if err != nil {
		return nil, err
	}
	call, ok := e.(*ast.CallExpr)
	name := ""
	if ok {
		switch fun := call.Fun.(type) {
		case *ast.Ident:
			name = fun.Name
		case *ast.SelectorExpr:
			name = fun.Sel.Name
		}
	}
	if name == "" || !preds[name] {
		return nil, fmt.Errorf("%q is not an instance of a predicate of this "+
			"file (predicates in .gobra files are not read)", text)
	}
	return e, nil
}

// foldStatements returns the statements for the clause c (fold P(x),
// unfold P(x), or defer of one of them): an assertion of P(x).
func foldStatements(fset *token.FileSet, c gobraClause, cprover string,
	preds map[string]bool) ([]ast.Stmt, error) {
	keyword, text, deferred := c.keyword, c.text, false
	if keyword == "defer" {
		deferred = true
		keyword = text
		if i := strings.IndexAny(text, " \t"); i >= 0 {
			keyword = text[:i]
			text = text[i:]
		}
	}
	if keyword != "fold" && keyword != "unfold" {
		return nil, fmt.Errorf("%s: the Gobra annotation \"defer %s\" is not "+
			"supported yet", c.pos, keyword)
	}
	e, err := predicateInstance(fset, c, text, preds)
	if err != nil {
		return nil, fmt.Errorf("%s: %v", c.pos, err)
	}
	call := cproverCall(cprover, "Assert", e, c.at)
	call.(*ast.ExprStmt).X.(*ast.CallExpr).Args = append(
		call.(*ast.ExprStmt).X.(*ast.CallExpr).Args,
		&ast.BasicLit{ValuePos: c.at, Kind: token.STRING, Value: fmt.Sprintf(
			"%q", "Gobra "+keyword+" "+strings.TrimSpace(text))})
	if !deferred {
		return []ast.Stmt{call}, nil
	}
	return []ast.Stmt{&ast.DeferStmt{Defer: c.at, Call: &ast.CallExpr{
		Fun: &ast.FuncLit{Type: &ast.FuncType{Func: c.at,
			Params: &ast.FieldList{}},
			Body: &ast.BlockStmt{Lbrace: c.at, List: []ast.Stmt{call},
				Rbrace: c.at}},
		Lparen: c.at, Rparen: c.at}}}, nil
}

// packageInvariants returns, for the //@ pkgInvariant e and //@ dup
// pkgInvariant e lines of f (marked used), a function init that asserts
// them: they hold after the initialisation of the package (of the
// variables and, as it comes last, by the init functions of this file).
func packageInvariants(fset *token.FileSet, f *ast.File, cprover func() string,
	used map[*ast.CommentGroup]bool) (*ast.FuncDecl, []error) {
	var stmts []ast.Stmt
	var errs []error
	for _, group := range f.Comments {
		if used[group] || !isGobraComment(group) {
			continue
		}
		clauses := gobraClauses(fset, group)
		only := len(clauses) > 0
		for _, c := range clauses {
			only = only && (c.keyword == "pkgInvariant" || c.keyword == "dup" &&
				strings.HasPrefix(c.text, "pkgInvariant "))
		}
		if !only {
			continue
		}
		used[group] = true
		for _, c := range clauses {
			text := c.text
			if c.keyword == "dup" {
				text = strings.TrimSpace(strings.TrimPrefix(text, "pkgInvariant"))
			}
			expr, err := gobraExpr(predicateConjuncts(text), cprover())
			var e ast.Expr
			if err == nil {
				e, err = parseAt(fset, expr, c.pos)
			}
			if err != nil {
				errs = append(errs, fmt.Errorf("%s: %v", c.pos, err))
				continue
			}
			call := cproverCall(cprover(), "Assert", e, c.at)
			call.(*ast.ExprStmt).X.(*ast.CallExpr).Args = append(
				call.(*ast.ExprStmt).X.(*ast.CallExpr).Args,
				&ast.BasicLit{ValuePos: c.at, Kind: token.STRING, Value: fmt.Sprintf(
					"%q", "Gobra package invariant "+strings.TrimSpace(text))})
			stmts = append(stmts, call)
		}
	}
	if len(stmts) == 0 {
		return nil, errs
	}
	return &ast.FuncDecl{Name: ast.NewIdent("init"),
		Type: &ast.FuncType{Params: &ast.FieldList{}},
		Body: &ast.BlockStmt{List: stmts}}, errs
}

// terminationCheck installs, for the termination measure measure (decreases
// e1, ..., en) of function fn, the check that the direct recursive calls
// of fn decrease it (lexicographically; Viper's order of integers: e < e'
// and 0 <= e'): the values on entry, in variables, and a closure with fn's
// parameters that asserts it, through which the recursive calls pass
// their arguments (f(cbmcDecreases(args))), so that the measure is
// evaluated exactly when the call is. It returns the statements to insert
// after the specification (none without recursive calls). Mutual
// recursion, methods and variadic functions are only bounded by the
// unwinding (its assertions).
func terminationCheck(fset *token.FileSet, fn *ast.FuncDecl, c gobraClause,
	cprover string) ([]ast.Stmt, error) {
	measure := strings.TrimSpace(c.text)
	if measure == "" || measure == "_" || fn.Recv != nil || fn.Body == nil ||
		fn.Type.Params == nil || len(fn.Type.Params.List) == 0 {
		return nil, nil
	}
	if strings.Contains(" "+measure+" ", " if ") {
		return nil, fmt.Errorf("%s: conditional termination measures are "+
			"not supported yet", c.pos)
	}
	var params []string
	var types []string
	for _, field := range fn.Type.Params.List {
		if _, variadic := field.Type.(*ast.Ellipsis); variadic {
			return nil, nil
		}
		var b strings.Builder
		printer.Fprint(&b, token.NewFileSet(), field.Type)
		for _, n := range field.Names {
			if n.Name == "_" {
				return nil, nil
			}
			params = append(params, n.Name)
			types = append(types, b.String())
		}
	}
	if len(params) == 0 {
		return nil, nil
	}
	// the direct recursive calls
	var calls []*ast.CallExpr
	ast.Inspect(fn.Body, func(n ast.Node) bool {
		if call, ok := n.(*ast.CallExpr); ok {
			if id, ok := call.Fun.(*ast.Ident); ok && id.Name == fn.Name.Name &&
				len(call.Args) == len(params) && call.Ellipsis == token.NoPos {
				calls = append(calls, call)
			}
		}
		return true
	})
	if len(calls) == 0 {
		return nil, nil
	}
	parts := splitTop(measure, ",")
	var entries []string
	for i := range parts {
		parts[i] = strings.TrimSpace(parts[i])
		entries = append(entries, fmt.Sprintf("cbmcMeasure%d", i))
	}
	cond := ""
	for i := len(parts) - 1; i >= 0; i-- {
		smaller := fmt.Sprintf("(%s) < %s && 0 <= %s", parts[i], entries[i],
			entries[i])
		if cond == "" {
			cond = smaller
		} else {
			cond = fmt.Sprintf("%s || (%s) == %s && (%s)", smaller, parts[i],
				entries[i], cond)
		}
	}
	var sig []string
	for i := range params {
		sig = append(sig, params[i]+" "+types[i])
	}
	// on one line: the assertion's line is the clause's
	src := fmt.Sprintf("%s := %s; "+
		"cbmcDecreases := func(%s) (%s) { "+
		"%s.Assert(%s, %q); "+
		"return %s }",
		strings.Join(entries, ", "), strings.Join(parts, ", "),
		strings.Join(sig, ", "), strings.Join(types, ", "),
		cprover, cond, "Gobra termination measure "+measure+" of "+
			fn.Name.Name+" decreases", strings.Join(params, ", "))
	pos := c.pos
	pos.Column = 1
	stmts, err := parseStmtAt(fset, src, pos)
	if err != nil {
		return nil, fmt.Errorf("%s: %v", c.pos, err)
	}
	for _, call := range calls {
		call.Args = []ast.Expr{&ast.CallExpr{
			Fun:    &ast.Ident{NamePos: call.Lparen, Name: "cbmcDecreases"},
			Lparen: call.Lparen, Args: call.Args, Rparen: call.Rparen}}
	}
	return stmts, nil
}

// abstractBody is the body of the function fn without a body (whose
// specification Gobra trusts): the specification stmts, and an assertion
// that fails, as only its contract (--replace-call-with-contract) may
// replace a call of it.
func abstractBody(fn *ast.FuncDecl, stmts []ast.Stmt, cprover string) *ast.BlockStmt {
	pos := fn.Type.End()
	name := fn.Name.Name
	if fn.Recv != nil {
		name = receiverName(fn) + "." + name
	}
	call := cproverCall(cprover, "Assert", &ast.Ident{NamePos: pos,
		Name: "false"}, pos)
	call.(*ast.ExprStmt).X.(*ast.CallExpr).Args = append(
		call.(*ast.ExprStmt).X.(*ast.CallExpr).Args,
		&ast.BasicLit{ValuePos: pos, Kind: token.STRING, Value: fmt.Sprintf(
			"%q", "the function "+name+" has no body: its calls need "+
				"--replace-call-with-contract")})
	panicCall := &ast.ExprStmt{X: &ast.CallExpr{
		Fun: &ast.Ident{NamePos: pos, Name: "panic"}, Lparen: pos,
		Args: []ast.Expr{&ast.BasicLit{ValuePos: pos, Kind: token.STRING,
			Value: `"no body"`}}, Rparen: pos}}
	list := append(append([]ast.Stmt{}, stmts...), call, panicCall)
	return &ast.BlockStmt{Lbrace: pos, List: list, Rbrace: pos}
}

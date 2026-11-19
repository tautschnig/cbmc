package main

// Specifications in Gobra's syntax (Wolf et al., CAV 2021): comments
// `//@ requires e` (or `// @ requires e`) before a function declaration,
// and `//@ invariant e` before a for loop, are rewritten into calls of the
// cprover package (cprover.Requires, cprover.Ensures, cprover.Assigns,
// cprover.Old, cprover.Invariant, cprover.Decreases) as the first
// statements of the body, which the front-end converts to the contracts
// of CBMC (go_contracts.cpp). Only a part of Gobra's specification
// language has a meaning there; the rest is reported as an error, never
// dropped silently. See doc/architectural/go-verification-roadmap.md,
// stage 2.

import (
	"fmt"
	"go/ast"
	"go/parser"
	"go/printer"
	"go/token"
	"regexp"
	"strings"
)

// A clause of a specification: its keyword and the expression's text, at
// the position of the expression in the file.
type gobraClause struct {
	keyword string
	text    string
	pos     token.Position
	at      token.Pos // of the comment
}

// gobraClauses returns the clauses of the //@ lines of group.
func gobraClauses(fset *token.FileSet, group *ast.CommentGroup) []gobraClause {
	if group == nil {
		return nil
	}
	var clauses []gobraClause
	for _, c := range group.List {
		text := c.Text
		if !strings.HasPrefix(text, "//") {
			continue
		}
		body := strings.TrimPrefix(text, "//")
		trimmed := strings.TrimLeft(body, " \t")
		if !strings.HasPrefix(trimmed, "@") {
			continue
		}
		line := strings.TrimPrefix(trimmed, "@")
		lead := len(text) - len(line) // bytes before the clause
		rest := strings.TrimLeft(line, " \t")
		lead += len(line) - len(rest)
		keyword := rest
		if i := strings.IndexAny(rest, " \t("); i >= 0 {
			keyword = rest[:i]
		}
		expr := strings.TrimLeft(rest[len(keyword):], " \t")
		pos := fset.Position(c.Pos())
		pos.Column += lead + (len(rest) - len(expr))
		pos.Offset += lead + (len(rest) - len(expr))
		clauses = append(clauses, gobraClause{keyword, expr, pos, c.Pos()})
	}
	return clauses
}

// splitTop splits s at the top-level (outside brackets) occurrences of
// sep.
func splitTop(s, sep string) []string {
	var parts []string
	depth, start := 0, 0
	for i := 0; i < len(s); i++ {
		switch s[i] {
		case '(', '[', '{':
			depth++
		case ')', ']', '}':
			depth--
		}
		if depth == 0 && strings.HasPrefix(s[i:], sep) {
			parts = append(parts, s[start:i])
			start = i + len(sep)
			i += len(sep) - 1
		}
	}
	return append(parts, s[start:])
}

// gobraExpr rewrites Gobra's specification expression s into a Go
// expression: a ==> b (right-associative, weaker than ||) is !(a) || (b),
// and old(e) is cprover.Old(e). It reports what has no meaning here.
func gobraExpr(s, cprover string) (string, error) {
	for _, unsupported := range []string{"forall", "exists", "unfolding",
		"--*", "acc(", "perm(", " in ", "seq[", "set[", "mset[", "dict["} {
		if strings.Contains(s, unsupported) {
			return "", fmt.Errorf("%q in a specification expression is not "+
				"supported yet", strings.TrimSpace(unsupported))
		}
	}
	parts := splitTop(s, "==>")
	result := strings.TrimSpace(parts[len(parts)-1])
	for i := len(parts) - 2; i >= 0; i-- {
		result = "!(" + strings.TrimSpace(parts[i]) + ") || (" + result + ")"
	}
	// old(e), not as part of a longer name or a selector
	var b strings.Builder
	for i := 0; i < len(result); i++ {
		if strings.HasPrefix(result[i:], "old(") &&
			(i == 0 || !isIdentByte(result[i-1]) && result[i-1] != '.') {
			b.WriteString(cprover + ".Old(")
			i += len("old(") - 1
			continue
		}
		b.WriteByte(result[i])
	}
	return b.String(), nil
}

func isIdentByte(c byte) bool {
	return c == '_' || c >= '0' && c <= '9' || c >= 'a' && c <= 'z' ||
		c >= 'A' && c <= 'Z'
}

// accTarget returns, for a top-level conjunct acc(e) or acc(e, p) of a
// precondition, e and whether the permission is the full (write)
// permission.
func accTarget(conjunct string) (target string, write bool, ok bool) {
	c := strings.TrimSpace(conjunct)
	if !strings.HasPrefix(c, "acc(") || !strings.HasSuffix(c, ")") {
		return "", false, false
	}
	args := splitTop(c[len("acc("):len(c)-1], ",")
	target = strings.TrimSpace(args[0])
	if len(args) == 1 {
		return target, true, true
	}
	p := strings.TrimSpace(args[1])
	return target, p == "1" || p == "writePerm", true
}

// parseAt parses the Go expression text at position pos (so that the
// nodes have the positions of the comment).
func parseAt(fset *token.FileSet, text string, pos token.Position) (ast.Expr, error) {
	src := strings.Repeat("\n", pos.Line-1) + strings.Repeat(" ", pos.Column-1) + text
	return parser.ParseExprFrom(fset, pos.Filename, src, 0)
}

// parseStmtAt parses the Go statements text at position pos.
func parseStmtAt(fset *token.FileSet, text string, pos token.Position) ([]ast.Stmt, error) {
	const prefix = "package p\nfunc _() {\n"
	lines := pos.Line - 3
	if lines < 0 {
		lines = 0
	}
	src := prefix + strings.Repeat("\n", lines) +
		strings.Repeat(" ", pos.Column-1) + text + "\n}\n"
	f, err := parser.ParseFile(fset, pos.Filename, src, 0)
	if err != nil {
		return nil, err
	}
	return f.Decls[0].(*ast.FuncDecl).Body.List, nil
}

// cproverCall is the statement name(arg) of package cprover (as imported
// by the file as pkg).
func cproverCall(pkg, name string, arg ast.Expr, pos token.Pos) ast.Stmt {
	return &ast.ExprStmt{X: &ast.CallExpr{
		Fun: &ast.SelectorExpr{X: &ast.Ident{NamePos: pos, Name: pkg},
			Sel: &ast.Ident{NamePos: pos, Name: name}},
		Lparen: pos, Args: []ast.Expr{arg}, Rparen: pos}}
}

// gobraStatements returns the calls of package cprover for clauses (of a
// function if loop is false, else of a loop).
func gobraStatements(fset *token.FileSet, clauses []gobraClause, pkg string,
	loop bool) ([]ast.Stmt, error) {
	var stmts []ast.Stmt
	for _, c := range clauses {
		fail := func(format string, args ...any) error {
			return fmt.Errorf("%s: %s", c.pos, fmt.Sprintf(format, args...))
		}
		var names []string
		switch {
		case !loop && (c.keyword == "requires" || c.keyword == "ensures"):
			names = []string{map[string]string{"requires": "Requires",
				"ensures": "Ensures"}[c.keyword]}
		case !loop && c.keyword == "preserves":
			names = []string{"Requires", "Ensures"}
		case loop && c.keyword == "invariant":
			names = []string{"Invariant"}
		case loop && c.keyword == "decreases":
			names = []string{"Decreases"}
		case !loop && (c.keyword == "decreases" || c.keyword == "mayInit"):
			// a function's termination measure: see terminationCheck;
			// mayInit (may be called during the package's initialisation)
			// has no meaning without Gobra's permissions
			continue
		case !loop && c.keyword == "pure" && strings.TrimSpace(c.text) == "":
			// A pure function writes no state (but its own variables and
			// objects it allocates): an assigns clause without targets.
			call := cproverCall(pkg, "Assigns", nil, c.at)
			call.(*ast.ExprStmt).X.(*ast.CallExpr).Args = nil
			stmts = append(stmts, call)
			continue
		default:
			where := "a function"
			if loop {
				where = "a loop"
			}
			return nil, fail("the Gobra clause %q of %s is not supported yet",
				c.keyword, where)
		}
		// Permissions: acc(e) (full) in a precondition makes e a target of
		// the assigns clause; a fraction gives no write permission; in a
		// postcondition (permissions given back), and in invariants (the
		// loop's assigns are inferred), they are dropped.
		var conjuncts []string
		for _, conjunct := range splitTop(c.text, "&&") {
			target, write, isAcc := accTarget(conjunct)
			if !isAcc {
				conjuncts = append(conjuncts, conjunct)
				continue
			}
			if strings.HasSuffix(target, ")") {
				// a predicate instance: the predicate holds
				conjuncts = append(conjuncts, target)
				continue
			}
			if names[0] == "Requires" && write {
				e, err := parseAt(fset, target, c.pos)
				if err != nil {
					return nil, fail("%v", err)
				}
				stmts = append(stmts, cproverCall(pkg, "Assigns", e, c.at))
			}
		}
		if len(conjuncts) == 0 {
			continue
		}
		text, err := gobraExpr(strings.Join(conjuncts, "&&"), pkg)
		if err == nil {
			text, err = inlinePure(text, 4)
		}
		if err != nil {
			return nil, fail("%v", err)
		}
		for _, name := range names {
			e, err := parseAt(fset, text, c.pos)
			if err != nil {
				return nil, fail("%v", err)
			}
			stmts = append(stmts, cproverCall(pkg, name, e, c.at))
		}
	}
	return stmts, nil
}

// isGobraComment reports whether the comment group has a //@ line.
func isGobraComment(group *ast.CommentGroup) bool {
	for _, c := range group.List {
		body := strings.TrimLeft(strings.TrimPrefix(c.Text, "//"), " \t")
		if strings.HasPrefix(c.Text, "//") && strings.HasPrefix(body, "@") {
			return true
		}
	}
	return false
}

// desugarGobra rewrites the Gobra specifications of file f (see the top of
// this file); it returns the errors, one per unsupported specification.
func desugarGobra(fset *token.FileSet, f *ast.File) []error {
	var errs []error
	used := map[*ast.CommentGroup]bool{}
	preds, errs := gobraPredicates(fset, f, used)
	predNames := map[string]bool{}
	for _, p := range preds {
		predNames[p.Name.Name] = true
	}
	gobraPureDecls = map[string]*ast.FuncDecl{}
	for _, d := range f.Decls {
		if fn, ok := d.(*ast.FuncDecl); ok && fn.Recv == nil && gobraPure[fn.Name.Name] {
			gobraPureDecls[fn.Name.Name] = fn
		}
	}
	gobraPureMethods = map[string]*ast.FuncDecl{}
	for _, p := range preds {
		if p.Recv == nil {
			gobraPureDecls[p.Name.Name] = p
		} else if _, twice := gobraPureMethods[p.Name.Name]; twice {
			gobraPureMethods[p.Name.Name] = nil
		} else {
			gobraPureMethods[p.Name.Name] = p
		}
	}
	pkg := ""
	for _, imp := range f.Imports {
		if imp.Path.Value == `"`+cproverPath+`"` {
			pkg = cproverPath
			if imp.Name != nil {
				pkg = imp.Name.Name
			}
		}
	}
	addedImport := false
	cprover := func() string {
		if pkg == "" {
			pkg = cproverPath
			addedImport = true
		}
		return pkg
	}
	cmap := ast.NewCommentMap(fset, f, f.Comments)
	prepend := func(body *ast.BlockStmt, stmts []ast.Stmt) {
		body.List = append(stmts, body.List...)
	}
	specs := interfaceSpecs(fset, f, used)
	methodSets := receiverMethods(f)
	var proofs []*ast.FuncDecl
	ast.Inspect(f, func(n ast.Node) bool {
		switch x := n.(type) {
		case *ast.BlockStmt:
			// //@ assert e before a statement (or at the end of the block):
			// cprover.Assert(e, ...)
			convert := func(group *ast.CommentGroup) []ast.Stmt {
				clauses := gobraClauses(fset, group)
				asserts := len(clauses) > 0
				for _, c := range clauses {
					asserts = asserts && (c.keyword == "assert" ||
						c.keyword == "assume" || c.keyword == "ghost" ||
						c.keyword == "fold" || c.keyword == "unfold" ||
						c.keyword == "defer")
				}
				if !asserts {
					return nil
				}
				used[group] = true
				var list []ast.Stmt
				for _, c := range clauses {
					if c.keyword == "fold" || c.keyword == "unfold" ||
						c.keyword == "defer" {
						stmts, err := foldStatements(fset, c, cprover(), predNames)
						if err != nil {
							errs = append(errs, err)
						}
						list = append(list, stmts...)
						continue
					}
					if c.keyword == "ghost" {
						// ghost code: a statement that CBMC executes
						ghost, err := parseStmtAt(fset, c.text, c.pos)
						if err != nil {
							errs = append(errs, fmt.Errorf("%s: %v", c.pos, err))
							continue
						}
						list = append(list, ghost...)
						continue
					}
					text, err := gobraExpr(c.text, cprover())
					if err == nil && c.keyword == "assume" {
						var e ast.Expr
						e, err = parseAt(fset, text, c.pos)
						if err == nil {
							list = append(list, cproverCall(cprover(), "Assume", e, c.at))
							continue
						}
					}
					var e ast.Expr
					if err == nil {
						e, err = parseAt(fset, text, c.pos)
					}
					if err != nil {
						errs = append(errs, fmt.Errorf("%s: %v", c.pos, err))
						continue
					}
					call := cproverCall(cprover(), "Assert", e, c.at)
					call.(*ast.ExprStmt).X.(*ast.CallExpr).Args = append(
						call.(*ast.ExprStmt).X.(*ast.CallExpr).Args,
						&ast.BasicLit{ValuePos: c.at, Kind: token.STRING,
							Value: fmt.Sprintf("%q", "Gobra assertion "+
								strings.TrimSpace(c.text))})
					list = append(list, call)
				}
				return list
			}
			var list []ast.Stmt
			for _, stmt := range x.List {
				for _, group := range cmap[stmt] {
					if !isGobraComment(group) || group.End() > stmt.Pos() {
						continue
					}
					list = append(list, convert(group)...)
				}
				list = append(list, stmt)
			}
			// after the last statement
			after := x.Lbrace
			if len(x.List) > 0 {
				after = x.List[len(x.List)-1].End()
			}
			for _, group := range f.Comments {
				if !used[group] && isGobraComment(group) &&
					group.Pos() > after && group.End() < x.Rbrace {
					list = append(list, convert(group)...)
				}
			}
			x.List = list
		case *ast.FuncDecl:
			// The specification of an interface's method, for the methods
			// of the types (of this file) that implement it (by name). A
			// method with a specification of its own keeps it, and a
			// wrapper with the interface's specification that calls it
			// checks behavioural subtyping (see implementationProof).
			if x.Recv != nil && x.Body != nil {
				own := x.Doc != nil && isGobraComment(x.Doc)
				var inherited []ast.Stmt
				for _, spec := range specs {
					stmts, err := spec.instance(fset, x, methodSets, cprover)
					if err != nil {
						errs = append(errs, err)
					}
					if own && len(stmts) > 0 {
						proofs = append(proofs, implementationProof(x, spec, stmts))
					} else {
						inherited = append(inherited, stmts...)
					}
				}
				if len(inherited) > 0 {
					prepend(x.Body, inherited)
					return true
				}
			}
			if x.Doc == nil || !isGobraComment(x.Doc) {
				return true
			}
			used[x.Doc] = true
			clauses := gobraClauses(fset, x.Doc)
			stmts, err := gobraStatements(fset, clauses, cprover(), false)
			if err != nil {
				errs = append(errs, err)
				return true
			}
			if x.Body == nil {
				x.Body = abstractBody(x, stmts, cprover())
				return false
			}
			for _, c := range clauses {
				if c.keyword != "decreases" {
					continue
				}
				check, err := terminationCheck(fset, x, c, cprover())
				if err != nil {
					errs = append(errs, err)
				}
				stmts = append(stmts, check...)
			}
			prepend(x.Body, stmts)
		case *ast.ForStmt, *ast.RangeStmt:
			for _, group := range cmap[n] {
				if !isGobraComment(group) || group.End() > n.Pos() {
					continue
				}
				used[group] = true
				stmts, err := gobraStatements(fset, gobraClauses(fset, group),
					cprover(), true)
				if err != nil {
					errs = append(errs, err)
					continue
				}
				if loop, ok := n.(*ast.ForStmt); ok {
					prepend(loop.Body, stmts)
				} else {
					prepend(n.(*ast.RangeStmt).Body, stmts)
				}
			}
		}
		return true
	})
	for _, proof := range proofs {
		f.Decls = append(f.Decls, proof)
	}
	for _, p := range preds {
		f.Decls = append(f.Decls, p)
	}
	invariants, invErrs := packageInvariants(fset, f, cprover, used)
	errs = append(errs, invErrs...)
	if invariants != nil {
		f.Decls = append(f.Decls, invariants)
	}
	// Other //@ lines (ghost code, predicates, ...) have no meaning yet.
	for _, group := range f.Comments {
		if used[group] || !isGobraComment(group) {
			continue
		}
		keyword := ""
		if clauses := gobraClauses(fset, group); len(clauses) > 0 {
			keyword = clauses[0].keyword
		}
		errs = append(errs, fmt.Errorf("%s: the Gobra annotation %q (other "+
			"than a function's or a loop's specification, or an assertion, "+
			"assumption or ghost statement before a statement) is not "+
			"supported yet", fset.Position(group.Pos()), keyword))
	}
	if addedImport {
		spec := &ast.ImportSpec{Path: &ast.BasicLit{Kind: token.STRING,
			Value: `"` + cproverPath + `"`}}
		f.Imports = append(f.Imports, spec)
		f.Decls = append([]ast.Decl{&ast.GenDecl{Tok: token.IMPORT,
			Specs: []ast.Spec{spec}}}, f.Decls...)
	}
	return errs
}

// The specification of a method of an interface.
type interfaceSpec struct {
	iface           string
	methods         map[string]bool // of the interface
	method          string
	params, results []string
	clauses         []gobraClause
}

// interfaceSpecs returns the specifications of the methods of the
// interfaces of file f (marking their comments used).
func interfaceSpecs(fset *token.FileSet, f *ast.File,
	used map[*ast.CommentGroup]bool) []interfaceSpec {
	var specs []interfaceSpec
	names := func(list *ast.FieldList) []string {
		var result []string
		if list == nil {
			return result
		}
		for _, field := range list.List {
			if len(field.Names) == 0 {
				result = append(result, "")
			}
			for _, n := range field.Names {
				result = append(result, n.Name)
			}
		}
		return result
	}
	for _, decl := range f.Decls {
		gen, ok := decl.(*ast.GenDecl)
		if !ok || gen.Tok != token.TYPE {
			continue
		}
		for _, s := range gen.Specs {
			typeSpec := s.(*ast.TypeSpec)
			iface, ok := typeSpec.Type.(*ast.InterfaceType)
			if !ok {
				continue
			}
			methods := map[string]bool{}
			for _, m := range iface.Methods.List {
				for _, n := range m.Names {
					methods[n.Name] = true
				}
			}
			for _, m := range iface.Methods.List {
				if len(m.Names) != 1 || m.Doc == nil || !isGobraComment(m.Doc) {
					continue
				}
				used[m.Doc] = true
				ft := m.Type.(*ast.FuncType)
				specs = append(specs, interfaceSpec{typeSpec.Name.Name, methods,
					m.Names[0].Name,
					names(ft.Params), names(ft.Results),
					gobraClauses(fset, m.Doc)})
			}
		}
	}
	return specs
}

// receiverMethods returns, for each receiver type of the methods of file
// f, the names of its methods.
func receiverMethods(f *ast.File) map[string]map[string]bool {
	result := map[string]map[string]bool{}
	for _, decl := range f.Decls {
		fn, ok := decl.(*ast.FuncDecl)
		if !ok || fn.Recv == nil || len(fn.Recv.List) != 1 {
			continue
		}
		name := receiverName(fn)
		if result[name] == nil {
			result[name] = map[string]bool{}
		}
		result[name][fn.Name.Name] = true
	}
	return result
}

func receiverName(fn *ast.FuncDecl) string {
	t := fn.Recv.List[0].Type
	if star, ok := t.(*ast.StarExpr); ok {
		t = star.X
	}
	if id, ok := t.(*ast.Ident); ok {
		return id.Name
	}
	return ""
}

// instance returns the specification for method fn, if its receiver type
// has all methods of the interface (with the interface's names of
// parameters and results replaced by fn's).
func (spec interfaceSpec) instance(fset *token.FileSet, fn *ast.FuncDecl,
	methodSets map[string]map[string]bool,
	cprover func() string) ([]ast.Stmt, error) {
	if fn.Name.Name != spec.method {
		return nil, nil
	}
	set := methodSets[receiverName(fn)]
	for m := range spec.methods {
		if !set[m] {
			return nil, nil
		}
	}
	rename := map[string]string{}
	add := func(from []string, list *ast.FieldList) bool {
		var to []string
		if list != nil {
			for _, field := range list.List {
				if len(field.Names) == 0 {
					to = append(to, "")
				}
				for _, n := range field.Names {
					to = append(to, n.Name)
				}
			}
		}
		if len(to) != len(from) {
			return false
		}
		for i := range from {
			if from[i] != "" {
				if to[i] == "" || to[i] == "_" {
					return false
				}
				rename[from[i]] = to[i]
			}
		}
		return true
	}
	if !add(spec.params, fn.Type.Params) || !add(spec.results, fn.Type.Results) {
		return nil, fmt.Errorf("%s: the method implements a specified method "+
			"of an interface, but names its parameters or results not as the "+
			"specification needs", fset.Position(fn.Pos()))
	}
	stmts, err := gobraStatements(fset, spec.clauses, cprover(), false)
	if err != nil {
		return nil, err
	}
	for _, stmt := range stmts {
		ast.Inspect(stmt, func(n ast.Node) bool {
			if sel, ok := n.(*ast.SelectorExpr); ok {
				ast.Inspect(sel.X, func(m ast.Node) bool {
					if id, ok := m.(*ast.Ident); ok && rename[id.Name] != "" {
						id.Name = rename[id.Name]
					}
					return true
				})
				return false
			}
			if id, ok := n.(*ast.Ident); ok && rename[id.Name] != "" {
				id.Name = rename[id.Name]
			}
			return true
		})
	}
	return stmts, nil
}

// implementationProof is the function cbmc_<T>_<I>_<m>, of fn's receiver
// (of type T) and parameters, with the specification spec (stmts) of
// method m of interface I, which calls fn (m): --enforce-contract of it
// (with --function, as nothing calls it), with
// --replace-call-with-contract of fn, proves that fn's own specification
// implies I's (behavioural subtyping): I's precondition implies fn's, and
// fn's postcondition I's.
func implementationProof(fn *ast.FuncDecl, spec interfaceSpec,
	stmts []ast.Stmt) *ast.FuncDecl {
	recv := *fn.Recv.List[0]
	name := "cbmcReceiver"
	if len(recv.Names) > 0 && recv.Names[0].Name != "_" {
		name = recv.Names[0].Name
	}
	recv.Names = []*ast.Ident{ast.NewIdent(name)}
	var args []ast.Expr
	variadic := false
	if fn.Type.Params != nil {
		for _, field := range fn.Type.Params.List {
			for _, n := range field.Names {
				args = append(args, ast.NewIdent(n.Name))
			}
			_, variadic = field.Type.(*ast.Ellipsis)
		}
	}
	call := &ast.CallExpr{Fun: &ast.SelectorExpr{
		X: ast.NewIdent(name), Sel: ast.NewIdent(fn.Name.Name)},
		Args: args}
	if variadic {
		call.Ellipsis = fn.Type.Params.Closing - 1
	}
	var last ast.Stmt = &ast.ExprStmt{X: call}
	if fn.Type.Results != nil && len(fn.Type.Results.List) > 0 {
		last = &ast.ReturnStmt{Results: []ast.Expr{call}}
	}
	params := copyFields(fn.Type.Params)
	if params == nil {
		params = &ast.FieldList{}
	}
	params.List = append([]*ast.Field{&recv}, params.List...)
	return &ast.FuncDecl{
		Name: ast.NewIdent("cbmc_" + receiverName(fn) + "_" + spec.iface + "_" +
			spec.method),
		Type: &ast.FuncType{Params: params, Results: copyFields(fn.Type.Results)},
		Body: &ast.BlockStmt{List: append(stmts, last)},
	}
}

// copyFields copies list, with new identifiers of the fields (which
// go/types defines; the types are shared).
func copyFields(list *ast.FieldList) *ast.FieldList {
	if list == nil {
		return nil
	}
	result := &ast.FieldList{}
	for _, field := range list.List {
		c := *field
		c.Names = nil
		for _, n := range field.Names {
			c.Names = append(c.Names, ast.NewIdent(n.Name))
		}
		result.List = append(result.List, &c)
	}
	return result
}

// The functions that Gobra's ghost code declares pure (by name; see
// gobraUncomment), which specifications may call (see inlinePure).
var (
	gobraPure  = map[string]bool{}
	pureFuncRe = regexp.MustCompile(`\bpure\s+(?:ghost\s+)?func\s+(\w+)`)
)

// The declarations of the pure functions of the file being desugared,
// and of its predicates that are methods (by name; nil if two types have
// one of that name).
var gobraPureDecls, gobraPureMethods map[string]*ast.FuncDecl

// inlinePure replaces, in the Go expression text, the calls of the pure
// functions of gobraPureDecls (whose bodies are a single return of an
// expression) by that expression, with the arguments for the parameters
// (to depth 4, for specifications by recursive functions): the contracts
// of CBMC have no calls.
func inlinePure(text string, depth int) (string, error) {
	if len(gobraPureDecls) == 0 && len(gobraPureMethods) == 0 {
		return text, nil
	}
	e, err := parser.ParseExpr(text)
	if err != nil {
		return text, nil // (reported where it is parsed)
	}
	print := func(n ast.Node) string {
		var b strings.Builder
		printer.Fprint(&b, token.NewFileSet(), n)
		return b.String()
	}
	type replacement struct {
		from, to int
		text     string
	}
	var replacements []replacement
	var failure error
	ast.Inspect(e, func(n ast.Node) bool {
		call, ok := n.(*ast.CallExpr)
		if !ok {
			return true
		}
		var fn *ast.FuncDecl
		var id *ast.Ident
		recv := ""
		switch fun := call.Fun.(type) {
		case *ast.Ident:
			id, fn = fun, gobraPureDecls[fun.Name]
		case *ast.SelectorExpr:
			m, ok := gobraPureMethods[fun.Sel.Name]
			if !ok {
				return true
			}
			if m == nil {
				failure = fmt.Errorf("the predicate %s in a specification is "+
					"a method of several types", fun.Sel.Name)
				return false
			}
			id, fn = fun.Sel, m
			recv = "(" + text[fun.X.Pos()-1:fun.X.End()-1] + ")"
		}
		if fn == nil {
			return true
		}
		var ret *ast.ReturnStmt
		if fn.Body != nil && len(fn.Body.List) == 1 {
			ret, _ = fn.Body.List[0].(*ast.ReturnStmt)
		}
		if ret == nil || len(ret.Results) != 1 {
			failure = fmt.Errorf("the pure function %s in a specification is "+
				"not a single return of an expression", id.Name)
			return false
		}
		// the body, with the arguments (as text) for the parameters
		args := map[string]string{}
		if recv != "" && len(fn.Recv.List[0].Names) == 1 {
			args[fn.Recv.List[0].Names[0].Name] = recv
		}
		k := 0
		for _, field := range fn.Type.Params.List {
			for _, name := range field.Names {
				if k < len(call.Args) {
					a := call.Args[k]
					args[name.Name] = "(" + text[a.Pos()-1:a.End()-1] + ")"
				}
				k++
			}
		}
		body := print(ret.Results[0])
		be, err := parser.ParseExpr(body)
		if err != nil {
			failure = err
			return false
		}
		var parts []replacement
		ast.Inspect(be, func(m ast.Node) bool {
			if sel, ok := m.(*ast.SelectorExpr); ok {
				ast.Inspect(sel.X, func(x ast.Node) bool {
					if id, ok := x.(*ast.Ident); ok && args[id.Name] != "" {
						parts = append(parts, replacement{int(id.Pos()) - 1,
							int(id.End()) - 1, args[id.Name]})
					}
					return true
				})
				return false
			}
			if id, ok := m.(*ast.Ident); ok && args[id.Name] != "" {
				parts = append(parts, replacement{int(id.Pos()) - 1,
					int(id.End()) - 1, args[id.Name]})
			}
			return true
		})
		var b strings.Builder
		last := 0
		for _, p := range parts {
			b.WriteString(body[last:p.from])
			b.WriteString(p.text)
			last = p.to
		}
		b.WriteString(body[last:])
		replacements = append(replacements, replacement{int(call.Pos()) - 1,
			int(call.End()) - 1, "(" + b.String() + ")"})
		return false
	})
	if failure != nil {
		return "", failure
	}
	if len(replacements) == 0 {
		return text, nil
	}
	if depth == 0 {
		return "", fmt.Errorf("pure functions in a specification calling " +
			"pure functions more than 4 deep")
	}
	var b strings.Builder
	last := 0
	for _, r := range replacements {
		b.WriteString(text[last:r.from])
		b.WriteString(r.text)
		last = r.to
	}
	b.WriteString(text[last:])
	return inlinePure(b.String(), depth-1)
}

// gobraUncomment turns the ghost code of Gobra in src into Go code, in
// place (each removed character becomes a space, so that positions do not
// change): the markers of /*@ ... @*/ (ghost parameters, results and
// arguments within a line, which start with a comma, and blocks of ghost
// declarations over several lines), the keyword ghost, the lines pure,
// ghost and decreases ... of declarations in such blocks, and //@ ghost
// before Go code; /*@@@*/ (Gobra's marker of variables whose address is
// taken) is a comment. A block with constructs that only Gobra has
// (predicates, quantifiers, permissions, implications) stays a comment.
// For ghost code, CBMC's semantics is Go's: it executes it.
func gobraUncomment(src []byte) []byte {
	out := append([]byte(nil), src...)
	blank := func(from, to int) {
		for i := from; i < to; i++ {
			if out[i] != '\n' {
				out[i] = ' '
			}
		}
	}
	gobraOnly := []string{"pred ", "forall ", "exists ", "==>", "acc(",
		"perm(", "fold ", "unfold", "domain", "seq[", "set[", "dict["}
	for i := 0; i+3 <= len(out); i++ {
		// skip strings and line comments
		switch {
		case out[i] == '"' || out[i] == '`':
			q := out[i]
			for i++; i < len(out) && out[i] != q; i++ {
				if q == '"' && out[i] == '\\' {
					i++
				}
			}
			continue
		case out[i] == '/' && out[i+1] == '/':
			start := i
			for i < len(out) && out[i] != '\n' {
				i++
			}
			// //@ ghost <Go code>: the code
			line := string(out[start:i])
			rest := strings.TrimLeft(strings.TrimPrefix(line, "//"), " \t")
			if strings.HasPrefix(rest, "@") {
				rest = strings.TrimLeft(rest[1:], " \t")
				if strings.HasPrefix(rest, "ghost ") {
					code := rest[len("ghost "):]
					only := false
					for _, s := range gobraOnly {
						only = only || strings.Contains(code, s)
					}
					if !only {
						blank(start, i-len(code))
					}
				}
			}
			continue
		case out[i] == '/' && out[i+1] == '*' && out[i+2] != '@':
			end := strings.Index(string(out[i+2:]), "*/")
			if end < 0 {
				return out
			}
			i += end + 3
			continue
		}
		if !(out[i] == '/' && out[i+1] == '*' && out[i+2] == '@') {
			continue
		}
		rel := strings.Index(string(out[i+3:]), "@*/")
		if rel < 0 {
			return out
		}
		start, end := i, i+3+rel+3 // of the comment
		content := string(out[start+3 : end-3])
		if strings.TrimSpace(content) == "@" || strings.TrimSpace(content) == "" {
			// /*@@@*/: a marker, a comment
			i = end - 1
			continue
		}
		only := false
		for _, s := range gobraOnly {
			only = only || strings.Contains(content, s)
		}
		// within a line, only ghost parameters, results and arguments
		// (", ghost y int", ", y"), not names of closures (func /*@ g @*/)
		inline := !strings.Contains(content, "\n")
		if only || inline && !strings.HasPrefix(strings.TrimSpace(content), ",") {
			i = end - 1
			continue
		}
		blank(start, start+3)
		blank(end-3, end)
		for _, m := range pureFuncRe.FindAllStringSubmatch(content, -1) {
			gobraPure[m[1]] = true
		}
		// the keyword ghost, and the lines of modifiers of declarations
		body := start + 3
		for j := body; j < end-3; {
			k := j
			for k < end-3 && out[k] != '\n' {
				k++
			}
			line := strings.TrimSpace(string(out[j:k]))
			if line == "ghost" || line == "pure" || line == "decreases" ||
				strings.HasPrefix(line, "decreases ") {
				blank(j, k)
			}
			j = k + 1
		}
		text := string(out[body : end-3])
		for _, kw := range []string{"ghost ", "pure "} {
			for off := 0; ; {
				p := strings.Index(text[off:], kw)
				if p < 0 {
					break
				}
				p += off
				if p == 0 || !isIdentByte(text[p-1]) {
					blank(body+p, body+p+len(kw)-1)
				}
				off = p + len(kw)
			}
			text = string(out[body : end-3])
		}
		i = end - 1
	}
	return out
}

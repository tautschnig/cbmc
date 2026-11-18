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
	"go/token"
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
	ast.Inspect(f, func(n ast.Node) bool {
		switch x := n.(type) {
		case *ast.BlockStmt:
			// //@ assert e before a statement: cprover.Assert(e, ...)
			var list []ast.Stmt
			for _, stmt := range x.List {
				for _, group := range cmap[stmt] {
					if !isGobraComment(group) || group.End() > stmt.Pos() {
						continue
					}
					clauses := gobraClauses(fset, group)
					asserts := len(clauses) > 0
					for _, c := range clauses {
						asserts = asserts && (c.keyword == "assert" ||
							c.keyword == "assume" || c.keyword == "ghost")
					}
					if !asserts {
						continue
					}
					used[group] = true
					for _, c := range clauses {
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
				}
				list = append(list, stmt)
			}
			x.List = list
		case *ast.FuncDecl:
			if x.Doc == nil || !isGobraComment(x.Doc) {
				return true
			}
			used[x.Doc] = true
			if x.Body == nil {
				errs = append(errs, fmt.Errorf("%s: a Gobra specification of "+
					"a function without a body is not supported yet",
					fset.Position(x.Pos())))
				return true
			}
			stmts, err := gobraStatements(fset, gobraClauses(fset, x.Doc),
				cprover(), false)
			if err != nil {
				errs = append(errs, err)
				return true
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

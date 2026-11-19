package main

// Abstract goroutines (--go-abstract-goroutine f; item B3.6 of
// doc/architectural/go-verification-roadmap.md): in a whole-program run,
// the go statements that call f start, instead of f, an environment
// cbmcEnvironment_f with f's parameters, which asserts f's preconditions
// (its calls of cprover.Requires), then acts as any goroutine that keeps
// the lock invariants (cprover.Environment, rt.Environment: it may lock
// the mutex of an invariant, give the protected objects arbitrary values
// that satisfy it, and unlock it, once), and finally calls Done on f's
// *sync.WaitGroup parameters. f itself is verified by its contract, with
// --go-modular. The two runs are then a rely-guarantee pair: the
// whole-program run checks the invariants that f relies on (at each
// Unlock), and f's run (--go-modular) those that the environment assumes.
// The environment does not use f's channels (a warning says so).

import (
	"fmt"
	"go/ast"
	"go/printer"
	"go/token"
	"strconv"
	"strings"
)

// A list of strings that a flag may give several times.
type stringList []string

func (l *stringList) String() string     { return strings.Join(*l, ",") }
func (l *stringList) Set(s string) error { *l = append(*l, s); return nil }

// importedAs returns the name under which file f imports path, or "".
func importedAs(f *ast.File, path string) string {
	for _, imp := range f.Imports {
		if imp.Path.Value != strconv.Quote(path) {
			continue
		}
		if imp.Name != nil {
			return imp.Name.Name
		}
		return path[strings.LastIndex(path, "/")+1:]
	}
	return ""
}

// abstractGoroutines replaces, in files (the program's package), the go
// statements that call the functions functions by their environments (see
// the top of this file). It returns the errors and the warnings.
func abstractGoroutines(fset *token.FileSet, files []*ast.File,
	functions []string) (errs, warnings []error) {
	for _, name := range functions {
		var decl *ast.FuncDecl
		var file *ast.File
		for _, f := range files {
			for _, d := range f.Decls {
				if fn, ok := d.(*ast.FuncDecl); ok && fn.Recv == nil &&
					fn.Name.Name == name && fn.Body != nil {
					decl, file = fn, f
				}
			}
		}
		if decl == nil {
			errs = append(errs, fmt.Errorf("--go-abstract-goroutine %s: the "+
				"program's package has no function %s with a body", name, name))
			continue
		}
		env := environmentDecl(fset, file, decl, &warnings)
		file.Decls = append(file.Decls, env)
		calls := 0
		for _, f := range files {
			ast.Inspect(f, func(n ast.Node) bool {
				if g, ok := n.(*ast.GoStmt); ok {
					if id, ok := g.Call.Fun.(*ast.Ident); ok && id.Name == name {
						id.Name = env.Name.Name
						calls++
					}
				}
				return true
			})
		}
		if calls == 0 {
			warnings = append(warnings, fmt.Errorf("--go-abstract-goroutine "+
				"%s: no go statement calls %s", name, name))
		}
	}
	return errs, warnings
}

// environmentDecl returns the environment of the goroutines of fn (in
// file f).
func environmentDecl(fset *token.FileSet, f *ast.File, fn *ast.FuncDecl,
	warnings *[]error) *ast.FuncDecl {
	pos := fn.Pos()
	params := copyFields(fn.Type.Params)
	if params == nil {
		params = &ast.FieldList{}
	}
	syncName := importedAs(f, "sync")
	var body []ast.Stmt
	cprover := importName(f, cproverPath)
	// f's preconditions, asserted
	for _, stmt := range fn.Body.List {
		e, ok := stmt.(*ast.ExprStmt)
		if !ok {
			break
		}
		call, ok := e.X.(*ast.CallExpr)
		if !ok {
			break
		}
		sel, ok := call.Fun.(*ast.SelectorExpr)
		if !ok {
			break
		}
		if x, ok := sel.X.(*ast.Ident); !ok || x.Name != cprover {
			break
		}
		if sel.Sel.Name == "Requires" && len(call.Args) == 1 {
			// (a copy: go/types records the objects of its identifiers)
			var text strings.Builder
			printer.Fprint(&text, token.NewFileSet(), call.Args[0])
			pre, err := parseAt(fset, text.String(),
				fset.Position(call.Args[0].Pos()))
			if err != nil {
				continue
			}
			assert := cproverCall(cprover, "Assert", pre, call.Pos())
			assert.(*ast.ExprStmt).X.(*ast.CallExpr).Args = append(
				assert.(*ast.ExprStmt).X.(*ast.CallExpr).Args,
				&ast.BasicLit{ValuePos: call.Pos(), Kind: token.STRING,
					Value: strconv.Quote("the precondition of the abstract " +
						"goroutine " + fn.Name.Name)})
			body = append(body, assert)
		}
	}
	envCall := cproverCall(cprover, "Environment", nil, pos)
	envCall.(*ast.ExprStmt).X.(*ast.CallExpr).Args = nil
	body = append(body, envCall)
	// the parameters: named (for the preconditions and for Done)
	k := 0
	for _, field := range params.List {
		if len(field.Names) == 0 {
			field.Names = []*ast.Ident{ast.NewIdent("")}
		}
		for _, n := range field.Names {
			if n.Name == "" || n.Name == "_" {
				n.Name = fmt.Sprintf("cbmcParam%d", k)
			}
			k++
			t := field.Type
			if star, ok := t.(*ast.StarExpr); ok {
				if sel, ok := star.X.(*ast.SelectorExpr); ok && syncName != "" &&
					sel.Sel.Name == "WaitGroup" {
					if x, ok := sel.X.(*ast.Ident); ok && x.Name == syncName {
						body = append(body, &ast.ExprStmt{X: &ast.CallExpr{
							Fun: &ast.SelectorExpr{X: ast.NewIdent(n.Name),
								Sel: ast.NewIdent("Done")}}})
					}
				}
			}
			if _, ok := t.(*ast.ChanType); ok {
				*warnings = append(*warnings, fmt.Errorf("%s: the environment "+
					"of the abstract goroutine %s does not use its channel %s",
					fset.Position(field.Pos()), fn.Name.Name, n.Name))
			}
		}
	}
	return &ast.FuncDecl{
		Name: &ast.Ident{NamePos: pos, Name: "cbmcEnvironment_" + fn.Name.Name},
		Type: &ast.FuncType{Func: pos, Params: params},
		Body: &ast.BlockStmt{Lbrace: pos, List: body, Rbrace: pos}}
}

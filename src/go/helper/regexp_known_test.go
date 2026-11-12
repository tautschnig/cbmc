package main

import (
	"go/ast"
	"go/importer"
	"go/parser"
	"go/token"
	"go/types"
	"strings"
	"testing"
)

// TestKnownStrings checks which arguments of calls want(x) knownStrings
// knows, and their values.
func TestKnownStrings(t *testing.T) {
	const src = `package p

import "fmt"

type name string

const c = "c"

var (
	early = "e"
	dep   = want(early + "1", "e1") // ordered after early
	lit   = func() string { return want(early, "") }
)

var assigned = "a"

func set() { assigned = "b" }

var addressed = "x"
var _ = &addressed

func init() {
	ops := "=|<"
	want(fmt.Sprintf("^(%s)%s$", ops, c), "^(=|<)c$")
	want(fmt.Sprintf("%d-%s", 7, early), "7-e")
	want(early, "e")
	want(assigned, "")
	want(addressed, "")
	want(fmt.Sprintf("%v", 1.5), "")
	want(fmt.Sprintf("%s", name("n")), "")
	want(string(name("n")), "n")
	want(fmt.Sprint(c), "")
	again := "x"
	again = "y"
	want(again, "")
	func() { want(early, "e") }() // in init: after initialisation
}

func plain() {
	want(early, "") // may run during initialisation
	local := "l"
	want(local+c, "lc")
	fromEarly := early
	want(fromEarly, "")
}

func init() {
	fromEarly := early
	func() { want(fromEarly, "e") }()
}

func want(x, value string) string { return x }
`
	fset := token.NewFileSet()
	f, err := parser.ParseFile(fset, "p.go", src, 0)
	if err != nil {
		t.Fatal(err)
	}
	info := &types.Info{Types: map[ast.Expr]types.TypeAndValue{},
		Defs: map[*ast.Ident]types.Object{}, Uses: map[*ast.Ident]types.Object{}}
	conf := types.Config{Importer: importer.ForCompiler(fset, "source", nil)}
	if _, err := conf.Check("p", fset, []*ast.File{f}, info); err != nil {
		t.Fatal(err)
	}
	k := newKnownStrings(info, []*ast.File{f})
	checked := 0
	ast.Inspect(f, func(n ast.Node) bool {
		c, ok := n.(*ast.CallExpr)
		if !ok {
			return true
		}
		if id, ok := c.Fun.(*ast.Ident); !ok || id.Name != "want" ||
			len(c.Args) != 2 {
			return true
		}
		want := strings.Trim(c.Args[1].(*ast.BasicLit).Value, `"`)
		got, ok := k.value(c.Args[0])
		line := fset.Position(c.Pos()).Line
		if want == "" && ok {
			t.Errorf("line %d: knows %q, which it should not", line, got)
		} else if want != "" && (!ok || got != want) {
			t.Errorf("line %d: got %q (known %v), want %q", line, got, ok, want)
		}
		checked++
		return true
	})
	if checked != 17 {
		t.Errorf("checked %d calls, want 17", checked)
	}
}

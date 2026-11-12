// Patterns of regexp.MustCompile(P) that are not constants but whose value
// the helper knows: concatenations, conversions and fmt.Sprintf of known
// strings and integers, and string variables that are always their
// initialiser's known value (see knownStrings).

package main

import (
	"fmt"
	"go/ast"
	"go/constant"
	"go/token"
	"go/types"
	"math"
)

// knownStrings knows the string variables of files that are declared with
// an initialiser and never assigned otherwise, whose address is never
// taken. A package-level one of them is its initialiser's value from the
// end of its initialisation on: in initialisers that refer to it (which
// go/types orders after it), in init functions, and in other packages
// (which it is initialised before, as they import it). A local one is its
// initialiser's value wherever it is in scope.
type knownStrings struct {
	info   *types.Info
	inits  map[*types.Var]ast.Expr // the variables' initialisers
	values map[*types.Var]string   // memo of value
	active map[*types.Var]bool     // being evaluated (initialisation cycles)
	// The ranges of the package-level initialisers (outside function
	// literals, which may run later) and of the bodies of init functions:
	// where a package-level variable of the same package is known.
	early []posRange
}

type posRange struct{ from, to token.Pos }

// newKnownStrings finds the variables of files (see knownStrings).
func newKnownStrings(info *types.Info, files []*ast.File) *knownStrings {
	k := &knownStrings{info: info, inits: map[*types.Var]ast.Expr{},
		values: map[*types.Var]string{}, active: map[*types.Var]bool{}}
	disqualified := map[*types.Var]bool{}
	define := func(id *ast.Ident, value ast.Expr) {
		if v, ok := info.Defs[id].(*types.Var); ok &&
			types.Identical(v.Type(), types.Typ[types.String]) {
			k.inits[v] = value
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
		for _, decl := range f.Decls {
			switch d := decl.(type) {
			case *ast.FuncDecl:
				if d.Recv == nil && d.Name.Name == "init" && d.Body != nil {
					k.early = append(k.early, posRange{d.Body.Pos(), d.Body.End()})
				}
			case *ast.GenDecl:
				if d.Tok != token.VAR {
					continue
				}
				for _, spec := range d.Specs {
					k.addEarly(spec.(*ast.ValueSpec))
				}
			}
		}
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
	for v := range k.inits {
		if disqualified[v] {
			delete(k.inits, v)
		}
	}
	return k
}

// addEarly records the ranges of the initialisers of spec, without their
// function literals.
func (k *knownStrings) addEarly(spec *ast.ValueSpec) {
	for _, value := range spec.Values {
		from := value.Pos()
		ast.Inspect(value, func(n ast.Node) bool {
			if lit, ok := n.(*ast.FuncLit); ok {
				k.early = append(k.early, posRange{from, lit.Pos()})
				from = lit.End()
				return false
			}
			return true
		})
		k.early = append(k.early, posRange{from, value.End()})
	}
}

// knownAt reports whether the package-level variable v is its
// initialiser's value at pos (see knownStrings).
func (k *knownStrings) knownAt(v *types.Var, pos token.Pos) bool {
	if v.Pkg().Scope().Innermost(pos) == nil {
		return true // in another package, which imports v's
	}
	for _, r := range k.early {
		if r.from <= pos && pos < r.to {
			return true
		}
	}
	return false
}

// value returns the value of x, a string, at its position, if the helper
// knows it.
func (k *knownStrings) value(x ast.Expr) (string, bool) {
	return k.valueAt(x, x.Pos())
}

// valueAt returns the value of x, which a variable's initialiser or the
// expression at pos contains, at pos.
func (k *knownStrings) valueAt(x ast.Expr, pos token.Pos) (string, bool) {
	x = ast.Unparen(x)
	if tv, ok := k.info.Types[x]; ok && tv.Value != nil {
		if tv.Value.Kind() != constant.String {
			return "", false
		}
		return constant.StringVal(tv.Value), true
	}
	switch x := x.(type) {
	case *ast.BinaryExpr:
		if x.Op != token.ADD {
			return "", false
		}
		l, ok := k.valueAt(x.X, pos)
		if !ok {
			return "", false
		}
		r, ok := k.valueAt(x.Y, pos)
		return l + r, ok
	case *ast.Ident:
		v, ok := k.info.Uses[x].(*types.Var)
		if !ok {
			return "", false
		}
		init, ok := k.inits[v]
		if !ok || k.active[v] {
			return "", false
		}
		if v.Parent() == v.Pkg().Scope() && !k.knownAt(v, pos) {
			return "", false
		}
		// The initialiser runs at its own position (a local variable's
		// where it is declared, before pos in its scope).
		pos = init.Pos()
		if s, ok := k.values[v]; ok {
			return s, true
		}
		k.active[v] = true
		s, ok := k.valueAt(init, pos)
		delete(k.active, v)
		if ok {
			k.values[v] = s
		}
		return s, ok
	case *ast.CallExpr:
		if tv, ok := k.info.Types[x.Fun]; ok && tv.IsType() {
			// A conversion between string types keeps the value.
			if len(x.Args) != 1 {
				return "", false
			}
			if b, ok := tv.Type.Underlying().(*types.Basic); !ok ||
				b.Kind() != types.String {
				return "", false
			}
			if !isStringType(k.info.Types[x.Args[0]].Type) {
				return "", false
			}
			return k.valueAt(x.Args[0], pos)
		}
		return k.sprintf(x, pos)
	}
	return "", false
}

// isStringType reports whether t is a string type.
func isStringType(t types.Type) bool {
	b, ok := t.(types.Type).Underlying().(*types.Basic)
	return ok && b.Info()&types.IsString != 0
}

// sprintf returns the value of a call fmt.Sprintf(format, args...) whose
// format and arguments are known strings or integer constants of the
// types string and int (whose formatting the helper's fmt.Sprintf then
// reproduces).
func (k *knownStrings) sprintf(c *ast.CallExpr, pos token.Pos) (string, bool) {
	sel, ok := ast.Unparen(c.Fun).(*ast.SelectorExpr)
	if !ok || c.Ellipsis.IsValid() || len(c.Args) == 0 {
		return "", false
	}
	f, ok := k.info.Uses[sel.Sel].(*types.Func)
	if !ok || f.Pkg() == nil || f.Pkg().Path() != "fmt" ||
		f.Name() != "Sprintf" {
		return "", false
	}
	format, ok := k.valueAt(c.Args[0], pos)
	if !ok {
		return "", false
	}
	var args []any
	for _, a := range c.Args[1:] {
		tv := k.info.Types[a]
		switch {
		case types.Identical(tv.Type, types.Typ[types.String]),
			types.Identical(tv.Type, types.Typ[types.UntypedString]):
			s, ok := k.valueAt(a, pos)
			if !ok {
				return "", false
			}
			args = append(args, s)
		case tv.Value != nil && tv.Value.Kind() == constant.Int &&
			(types.Identical(tv.Type, types.Typ[types.Int]) ||
				types.Identical(tv.Type, types.Typ[types.UntypedInt])):
			n, exact := constant.Int64Val(tv.Value)
			if !exact || n < math.MinInt32 || n > math.MaxInt32 {
				return "", false // an int of any target's size
			}
			args = append(args, int(n))
		default:
			return "", false
		}
	}
	return fmt.Sprintf(format, args...), true
}

// Inference of the annotations of modular verification (-infer): which
// fields of a struct its mutex protects, and the lock invariant, so that
// programs without annotations can be verified goroutine by goroutine
// (--go-modular).
//
// The analysis runs on the type-checked program (phase one), and its
// results are source: a function per struct type that publishes an
// object of the type (cbmcPublish<T>: the lock invariant with the
// protected fields, and the rest of the object frozen), and calls of it
// before the go statements that pass such an object to a goroutine. The
// helper then runs again on the program with these additions (phase two,
// with CBMC_GO_INFERRED naming them), as if the user had written them.
//
// Which fields a mutex protects (a lockset analysis, as in Eraser or
// RacerD): a field f of a struct type T with a field mu of type
// sync.Mutex (or sync.RWMutex, whose RLock counts as Lock) is protected
// by mu if an access x.f happens while x.mu is held. The locks held are tracked through the statements of each
// function (Lock adds x.mu, Unlock removes it, a deferred Unlock keeps it
// until the function returns, branches intersect), and from the calls of
// a method to its receiver (the locks held at all of its calls). The
// accesses of an object under construction (through a variable that the
// function initialises with new(T) or &T{...}, or in a method that only
// such objects call) do not count. The other fields are frozen when the
// object is published: a field written without the mutex is then
// reported where it is written.
//
// The lock invariant (Houdini): candidates from the program, the range of
// the constants of an enumeration type of a protected field, and the
// comparisons of the program between fields of the same object (as
// a <= b and a >= b), also under each value of such an enumeration
// (p.state != C || a <= b). Each candidate is asserted on its own when the
// object is published and at each Unlock, and assumed in the invariant,
// both guarded by cprover.Candidate(c): cbmc decides which candidates hold
// (Houdini, goto-checker/houdini_symex_checker.h). CBMC_GO_INFER_DROP
// names a file of candidates to leave out.
//
// The results of goroutines: an element s[i] of a slice or array that a
// goroutine started with a function literal writes, if it calls wg.Done(),
// is given to it (cprover.GiveElement before the go statement, and
// cprover.TakeElement when it starts), and back after wg.Wait().
//
// The variables accessed atomically: a package-level variable, a field
// x.f of a struct type of the program, or a local variable, whose address
// a function of sync/atomic takes (atomic.AddInt64(&x.f, 1)), is
// cprover.Atomic (in an init function, in the publication function of the
// struct type, and before the go statements that capture the local
// variable). The mutexes do not protect them.
package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"go/ast"
	"go/constant"
	"go/printer"
	"go/token"
	"go/types"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"sort"
	"strings"
)

// The results of the inference, for the second phase.
type inferred struct {
	// generated files, by package path: the publication functions
	Generated map[string]generatedFile `json:"generated"`
	// statements to insert before go statements
	Edits []inferEdit `json:"edits"`
}

type generatedFile struct {
	Name   string `json:"name"` // absolute file name
	Source string `json:"source"`
}

type inferEdit struct {
	File   string      `json:"file"`   // absolute file name
	Offset int         `json:"offset"` // of the statement
	Calls  []inferCall `json:"calls"`  // before it
	// statements before and after it (source, with "cprover." for the
	// package cprover)
	Before []string `json:"before"`
	After  []string `json:"after"`
}

// A call of the publication function of package Path (CbmcPublish<T>)
// with argument Arg (source).
type inferCall struct {
	Path string `json:"path"`
	Func string `json:"func"`
	Arg  string `json:"arg"`
}

// A struct type with a mutex, and what is inferred about it.
type lockedType struct {
	named   *types.Named
	mutexes []*types.Var // its fields of type sync.Mutex or sync.RWMutex
	// accesses of its fields, not during construction: per field, the
	// number with each mutex held, and whether some access writes
	held   map[*types.Var]map[*types.Var]int
	writes map[*types.Var]bool
	// the protected fields (in declaration order) and their mutex
	mutex     *types.Var
	protected []*types.Var
}

func isMutex(t types.Type) bool {
	n, ok := t.(*types.Named)
	if !ok || n.Obj().Pkg() == nil {
		return false
	}
	path := n.Obj().Pkg().Path()
	name := n.Obj().Name()
	return (name == "Mutex" || name == "RWMutex") &&
		(path == "sync" || path == modelPrefix+"sync")
}

func derefNamed(t types.Type) *types.Named {
	if p, ok := t.(*types.Pointer); ok {
		t = p.Elem()
	}
	n, _ := t.(*types.Named)
	return n
}

// A lock: a variable and a mutex field of the struct it holds or points
// to.
type lockKey struct {
	v  types.Object
	mu *types.Var
}

type lockSet map[lockKey]bool

func (s lockSet) copy() lockSet {
	c := lockSet{}
	for k := range s {
		c[k] = true
	}
	return c
}

func (s lockSet) intersect(o lockSet) lockSet {
	c := lockSet{}
	for k := range s {
		if o[k] {
			c[k] = true
		}
	}
	return c
}

// The entry lockset of a method's receiver: the mutexes of the receiver
// held at all of its calls (top: not computed yet; construction: only
// objects under construction call it).
type entryLocks struct {
	top          bool
	construction bool
	mutexes      map[*types.Var]bool
}

type inferrer struct {
	fset    *token.FileSet
	info    *types.Info
	types   map[*types.Named]*lockedType
	methods map[*types.Func]*ast.FuncDecl
	entry   map[*types.Func]*entryLocks
	// the calls of methods seen in the current round
	calls map[*types.Func][]entryLocks
	// comparisons between fields of one variable of a locked type
	comparisons map[*types.Named][]*ast.BinaryExpr
	compVar     map[*ast.BinaryExpr]types.Object
	files       []*ast.File
	// package-level variables: the number of accesses with each
	// package-level mutex held, and whether some access (not in an init
	// function) writes; the comparisons between them
	globalHeld   map[*types.Var]map[*types.Var]int
	globalWrites map[*types.Var]bool
	globalComps  []*ast.BinaryExpr
	// the variables that the functions of sync/atomic access: package
	// level, fields (by struct type, in declaration order), and local
	atomicGlobals map[*types.Var]bool
	atomicFields  map[*types.Named][]*types.Var
	atomicLocals  map[*types.Var]bool
	// the positions of the calls of sync/atomic on each variable
	atomicSites map[*types.Var][]token.Pos
}

// isAtomicFunc reports whether fn is a function of sync/atomic (not a
// method of its types).
func isAtomicFunc(fn *types.Func) bool {
	if fn == nil || fn.Pkg() == nil || isMethod(fn) {
		return false
	}
	path := fn.Pkg().Path()
	return path == "sync/atomic" || path == "cprover/std/sync/atomic"
}

// atomics finds the variables whose address the functions of sync/atomic
// take.
func (in *inferrer) atomics() {
	in.atomicGlobals = map[*types.Var]bool{}
	in.atomicFields = map[*types.Named][]*types.Var{}
	in.atomicLocals = map[*types.Var]bool{}
	in.atomicSites = map[*types.Var][]token.Pos{}
	seenField := map[*types.Var]bool{}
	for _, f := range in.files {
		ast.Inspect(f, func(n ast.Node) bool {
			call, ok := n.(*ast.CallExpr)
			if !ok || len(call.Args) == 0 {
				return true
			}
			var id *ast.Ident
			switch fun := ast.Unparen(call.Fun).(type) {
			case *ast.Ident:
				id = fun
			case *ast.SelectorExpr:
				id = fun.Sel
			}
			if id == nil {
				return true
			}
			if fn, _ := in.info.Uses[id].(*types.Func); !isAtomicFunc(fn) {
				return true
			}
			addr, ok := ast.Unparen(call.Args[0]).(*ast.UnaryExpr)
			if !ok || addr.Op != token.AND {
				return true
			}
			switch x := ast.Unparen(addr.X).(type) {
			case *ast.Ident:
				v, ok := in.info.Uses[x].(*types.Var)
				if !ok {
					return true
				}
				in.atomicSites[v] = append(in.atomicSites[v], call.Pos())
				if isGlobal(v) {
					in.atomicGlobals[v] = true
				} else {
					in.atomicLocals[v] = true
				}
			case *ast.SelectorExpr:
				s := in.info.Selections[x]
				if s == nil || s.Kind() != types.FieldVal || len(s.Index()) != 1 {
					return true
				}
				named := derefNamed(s.Recv())
				field := s.Obj().(*types.Var)
				if named == nil || named.TypeParams().Len() > 0 || seenField[field] {
					return true
				}
				seenField[field] = true
				in.atomicFields[named] = append(in.atomicFields[named], field)
			}
			return true
		})
	}
	for _, fields := range in.atomicFields {
		sort.Slice(fields, func(i, j int) bool { return fields[i].Pos() < fields[j].Pos() })
	}
}

// isAtomicField reports whether field f of n is accessed atomically.
func (in *inferrer) isAtomicField(n *types.Named, f *types.Var) bool {
	for _, a := range in.atomicFields[n] {
		if a == f {
			return true
		}
	}
	return false
}

// isGlobal reports whether v is a package-level variable.
func isGlobal(v types.Object) bool {
	gv, ok := v.(*types.Var)
	return ok && gv.Pkg() != nil && gv.Parent() == gv.Pkg().Scope()
}

// inferAnnotations analyses the user packages' files.
func inferAnnotations(fset *token.FileSet, info *types.Info,
	files []*ast.File, drop map[string]bool) (*inferred, []string) {
	in := &inferrer{fset: fset, info: info, types: map[*types.Named]*lockedType{},
		methods: map[*types.Func]*ast.FuncDecl{}, entry: map[*types.Func]*entryLocks{},
		comparisons: map[*types.Named][]*ast.BinaryExpr{},
		compVar:     map[*ast.BinaryExpr]types.Object{}, files: files}
	var warnings []string
	in.atomics()
	// The struct types with mutexes, and the methods.
	for _, f := range files {
		for _, d := range f.Decls {
			switch x := d.(type) {
			case *ast.GenDecl:
				for _, s := range x.Specs {
					ts, ok := s.(*ast.TypeSpec)
					if !ok {
						continue
					}
					obj, _ := info.Defs[ts.Name].(*types.TypeName)
					if obj == nil {
						continue
					}
					named, _ := obj.Type().(*types.Named)
					if named == nil || named.TypeParams().Len() > 0 {
						continue
					}
					st, ok := named.Underlying().(*types.Struct)
					if !ok {
						continue
					}
					lt := &lockedType{named: named,
						held:   map[*types.Var]map[*types.Var]int{},
						writes: map[*types.Var]bool{}}
					for i := 0; i < st.NumFields(); i++ {
						if isMutex(st.Field(i).Type()) {
							lt.mutexes = append(lt.mutexes, st.Field(i))
						}
					}
					if len(lt.mutexes) > 0 {
						in.types[named] = lt
					}
				}
			case *ast.FuncDecl:
				if fn, ok := info.Defs[x.Name].(*types.Func); ok && x.Recv != nil &&
					x.Body != nil {
					in.methods[fn] = x
					in.entry[fn] = &entryLocks{top: true}
				}
			}
		}
	}

	// The lockset analysis, until the entry locksets of the methods are
	// stable (they only shrink).
	for round := 0; round < 20; round++ {
		in.calls = map[*types.Func][]entryLocks{}
		for _, lt := range in.types {
			lt.held = map[*types.Var]map[*types.Var]int{}
			lt.writes = map[*types.Var]bool{}
		}
		in.comparisons = map[*types.Named][]*ast.BinaryExpr{}
		in.globalHeld = map[*types.Var]map[*types.Var]int{}
		in.globalWrites = map[*types.Var]bool{}
		in.globalComps = nil
		for _, f := range files {
			for _, d := range f.Decls {
				if fd, ok := d.(*ast.FuncDecl); ok && fd.Body != nil {
					in.function(fd)
				}
			}
		}
		changed := false
		for fn, e := range in.entry {
			next := in.meet(fn)
			if next.top != e.top || next.construction != e.construction ||
				len(next.mutexes) != len(e.mutexes) {
				changed = true
			}
			in.entry[fn] = next
		}
		if !changed {
			break
		}
	}
	// The protected fields: those accessed with a mutex held (the mutex
	// held most often).
	result := &inferred{Generated: map[string]generatedFile{}}
	var named []*types.Named
	for n := range in.types {
		named = append(named, n)
	}
	sort.Slice(named, func(i, j int) bool {
		return named[i].Obj().Pos() < named[j].Obj().Pos()
	})
	published := map[*types.Named]bool{}
	sources := map[string]*bytes.Buffer{}
	for _, n := range named {
		lt := in.types[n]
		st := n.Underlying().(*types.Struct)
		count := map[*types.Var]int{}
		for i := 0; i < st.NumFields(); i++ {
			for mu, k := range lt.held[st.Field(i)] {
				count[mu] += k
			}
		}
		for _, mu := range lt.mutexes {
			if lt.mutex == nil || count[mu] > count[lt.mutex] {
				lt.mutex = mu
			}
		}
		for i := 0; i < st.NumFields(); i++ {
			field := st.Field(i)
			// read-only fields (after construction) are frozen instead
			if lt.held[field][lt.mutex] > 0 && lt.writes[field] &&
				!isMutex(field.Type()) && !in.isAtomicField(n, field) {
				lt.protected = append(lt.protected, field)
			}
		}
		if len(lt.protected) == 0 {
			continue
		}
		if len(lt.protected)+len(in.atomicFields[n]) > 7 {
			warnings = append(warnings, fmt.Sprintf("%s: more than 7 fields "+
				"protected or atomic: not inferred", n.Obj().Name()))
			continue
		}
		if len(lt.protected) > 4 {
			warnings = append(warnings, fmt.Sprintf("%s: more than 4 fields "+
				"protected by %s: not inferred", n.Obj().Name(), lt.mutex.Name()))
			continue
		}
		pkg := n.Obj().Pkg()
		buf := sources[pkg.Path()]
		if buf == nil {
			buf = &bytes.Buffer{}
			fmt.Fprintf(buf, "package %s\n\nimport \"cprover\"\n", pkg.Name())
			sources[pkg.Path()] = buf
		}
		in.publication(buf, lt, drop)
		published[n] = true
	}
	// The struct types with atomic fields only (no protected fields): a
	// publication function that makes them atomic and freezes the rest.
	var atomicTypes []*types.Named
	for n := range in.atomicFields {
		if !published[n] {
			atomicTypes = append(atomicTypes, n)
		}
	}
	sort.Slice(atomicTypes, func(i, j int) bool {
		return atomicTypes[i].Obj().Pos() < atomicTypes[j].Obj().Pos()
	})
	for _, n := range atomicTypes {
		if len(in.atomicFields[n]) > 7 {
			warnings = append(warnings, fmt.Sprintf("%s: more than 7 atomic "+
				"fields: not inferred", n.Obj().Name()))
			continue
		}
		name := n.Obj().Name()
		buf := in.source(sources, n.Obj().Pkg())
		fmt.Fprintf(buf, "\n// CbmcPublish%s publishes *p (inferred by cbmc-go-helper -infer).\n", name)
		fmt.Fprintf(buf, "func CbmcPublish%s(p *%s) {\n\tif !cprover.Owned(p) {\n\t\treturn\n\t}\n", name, name)
		for _, f := range in.atomicFields[n] {
			fmt.Fprintf(buf, "\tcprover.Atomic(&p.%s)\n", f.Name())
		}
		fmt.Fprintf(buf, "\tcprover.Freeze(p)\n}\n")
		published[n] = true
	}
	in.globals(sources, drop)
	// The package-level variables accessed atomically.
	var atomicGlobals []*types.Var
	for v := range in.atomicGlobals {
		atomicGlobals = append(atomicGlobals, v)
	}
	sort.Slice(atomicGlobals, func(i, j int) bool { return atomicGlobals[i].Pos() < atomicGlobals[j].Pos() })
	for _, v := range atomicGlobals {
		buf := in.source(sources, v.Pkg())
		fmt.Fprintf(buf, "\n// %s is accessed atomically (inferred by cbmc-go-helper -infer).\n", v.Name())
		fmt.Fprintf(buf, "func init() {\n\tcprover.Atomic(&%s)\n}\n", v.Name())
	}
	for path, buf := range sources {
		dir, err := os.MkdirTemp("", "cbmc-infer-")
		if err != nil {
			warnings = append(warnings, err.Error())
			continue
		}
		result.Generated[path] = generatedFile{
			Name:   filepath.Join(dir, "cbmc_inferred.go"),
			Source: buf.String()}
	}
	// The go statements that pass objects of published types.
	for _, f := range files {
		ast.Inspect(f, func(n ast.Node) bool {
			g, ok := n.(*ast.GoStmt)
			if !ok {
				return true
			}
			edit := inferEdit{File: fset.Position(f.Pos()).Filename,
				Offset: fset.Position(g.Pos()).Offset}
			seenAtomic := map[*types.Var]bool{}
			add := func(e ast.Expr, t types.Type) {
				nt := derefNamed(t)
				if nt == nil || !published[nt] {
					return
				}
				arg := render(fset, e)
				if _, isPtr := t.(*types.Pointer); !isPtr {
					arg = "&" + arg
				}
				edit.Calls = append(edit.Calls, inferCall{
					Path: nt.Obj().Pkg().Path(),
					Func: "CbmcPublish" + nt.Obj().Name(), Arg: arg})
			}
			// the arguments, the receiver, and what a function literal
			// captures (only expressions without effects)
			call := g.Call
			if sel, ok := call.Fun.(*ast.SelectorExpr); ok && pure(sel.X) {
				if tv, ok := info.Types[sel.X]; ok {
					add(sel.X, tv.Type)
				}
			}
			// the local variables accessed atomically that the goroutine
			// gets (&n, or captured)
			atomicLocal := func(v *types.Var) {
				if v != nil && in.atomicLocals[v] && !seenAtomic[v] {
					seenAtomic[v] = true
					edit.Before = append(edit.Before,
						"cprover.Atomic(&"+v.Name()+")")
				}
			}
			for _, a := range call.Args {
				if tv, ok := info.Types[a]; ok && pure(a) {
					add(a, tv.Type)
				}
				if u, ok := ast.Unparen(a).(*ast.UnaryExpr); ok && u.Op == token.AND {
					if id, ok := ast.Unparen(u.X).(*ast.Ident); ok {
						v, _ := info.Uses[id].(*types.Var)
						atomicLocal(v)
					}
				}
			}
			if lit, ok := call.Fun.(*ast.FuncLit); ok {
				seen := map[types.Object]bool{}
				ast.Inspect(lit.Body, func(m ast.Node) bool {
					id, ok := m.(*ast.Ident)
					if !ok {
						return true
					}
					v, ok := info.Uses[id].(*types.Var)
					if !ok || seen[v] || v.Pos() >= lit.Pos() && v.Pos() < lit.End() ||
						v.Parent() == nil || v.Parent() == v.Pkg().Scope() {
						return true
					}
					seen[v] = true
					add(ast.NewIdent(id.Name), v.Type())
					atomicLocal(v)
					return true
				})
			}
			// the elements of slices that the goroutine writes and gives
			// back with a WaitGroup
			if lit, ok := call.Fun.(*ast.FuncLit); ok && len(lit.Body.List) > 0 {
				for _, el := range in.elementResults(call, lit) {
					edit.Before = append(edit.Before, el.give)
					result.Edits = append(result.Edits, inferEdit{
						File:   edit.File,
						Offset: fset.Position(lit.Body.List[0].Pos()).Offset,
						Before: []string{el.take}})
				}
			}
			if len(edit.Calls) > 0 || len(edit.Before) > 0 {
				result.Edits = append(result.Edits, edit)
			}
			return true
		})
	}
	result.Edits = append(result.Edits, in.channels()...)
	result.Edits = append(result.Edits, in.atomicsDone()...)
	result.Edits = mergeEdits(result.Edits)
	return result, warnings
}

// isWaitGroup reports whether t is sync.WaitGroup or a pointer to it.
func isWaitGroup(t types.Type) bool {
	n := derefNamed(t)
	if n == nil || n.Obj().Pkg() == nil {
		return false
	}
	path := n.Obj().Pkg().Path()
	return n.Obj().Name() == "WaitGroup" &&
		(path == "sync" || path == modelPrefix+"sync")
}

// An element that a goroutine writes and gives back: the statements of
// the go statement (give) and of the goroutine (take).
type elementResult struct{ give, take string }

// elementResults finds the elements s[i] that the function literal lit of
// the go statement's call writes, for a slice or array s and an index i
// that the goroutine gets (a captured variable, a parameter of lit, or a
// constant), if lit calls wg.Done() for a WaitGroup wg.
func (in *inferrer) elementResults(call *ast.CallExpr, lit *ast.FuncLit) []elementResult {
	inLit := func(o types.Object) bool {
		return o.Pos() >= lit.Pos() && o.Pos() < lit.End()
	}
	// the parameters of lit, and the arguments of the call (in the parent)
	params := map[types.Object]ast.Expr{}
	k := 0
	for _, field := range lit.Type.Params.List {
		for _, name := range field.Names {
			if k < len(call.Args) {
				params[in.info.Defs[name]] = call.Args[k]
			}
			k++
		}
	}
	// the expression of the parent for e (in lit), if it has one
	outer := func(e ast.Expr) (string, bool) {
		switch x := ast.Unparen(e).(type) {
		case *ast.BasicLit:
			return x.Value, true
		case *ast.Ident:
			o := in.info.Uses[x]
			if a, ok := params[o]; ok && pure(a) {
				return render(in.fset, a), true
			}
			if v, ok := o.(*types.Var); ok && !inLit(v) {
				return x.Name, true
			}
		}
		return "", false
	}
	var wg string
	ast.Inspect(lit.Body, func(n ast.Node) bool {
		c, ok := n.(*ast.CallExpr)
		if !ok {
			return true
		}
		sel, ok := c.Fun.(*ast.SelectorExpr)
		if !ok || sel.Sel.Name != "Done" {
			return true
		}
		tv, ok := in.info.Types[sel.X]
		if !ok || !isWaitGroup(tv.Type) {
			return true
		}
		if w, ok := outer(sel.X); ok && wg == "" {
			if _, isPtr := tv.Type.(*types.Pointer); isPtr {
				wg = w
			} else {
				wg = "&" + w
			}
		}
		return true
	})
	if wg == "" {
		return nil
	}
	var results []elementResult
	seen := map[string]bool{}
	ast.Inspect(lit.Body, func(n ast.Node) bool {
		a, ok := n.(*ast.AssignStmt)
		if !ok {
			return true
		}
		for _, lhs := range a.Lhs {
			ix, ok := ast.Unparen(lhs).(*ast.IndexExpr)
			if !ok {
				continue
			}
			id, ok := ast.Unparen(ix.X).(*ast.Ident)
			if !ok {
				continue
			}
			v, ok := in.info.Uses[id].(*types.Var)
			if !ok || inLit(v) {
				continue
			}
			switch v.Type().Underlying().(type) {
			case *types.Slice, *types.Array:
			default:
				continue
			}
			index, ok := outer(ix.Index)
			if !ok {
				continue
			}
			inner := render(in.fset, ix.Index)
			key := id.Name + "[" + inner + "]"
			if seen[key] || len(results) == 4 {
				continue
			}
			seen[key] = true
			results = append(results, elementResult{
				give: fmt.Sprintf("cprover.GiveElement(&%s[%s], %s)", id.Name, index, wg),
				take: fmt.Sprintf("cprover.TakeElement(&%s[%s])", id.Name, inner)})
		}
		return true
	})
	return results
}

// atomicsDone: after wg.Wait(), a variable whose calls of sync/atomic are
// all in function literals of go statements before it (in the same
// function) that end with wg.Done() (deferred, or their last statement)
// is the goroutine's again (cprover.AtomicDone): those goroutines are done.
func (in *inferrer) atomicsDone() []inferEdit {
	var edits []inferEdit
	for _, f := range in.files {
		file := in.fset.Position(f.Pos()).Filename
		// the function bodies (declarations and literals)
		var bodies []*ast.BlockStmt
		ast.Inspect(f, func(n ast.Node) bool {
			switch x := n.(type) {
			case *ast.FuncDecl:
				if x.Body != nil {
					bodies = append(bodies, x.Body)
				}
			case *ast.FuncLit:
				bodies = append(bodies, x.Body)
			}
			return true
		})
		for _, body := range bodies {
			ast.Inspect(body, func(n ast.Node) bool {
				if lit, ok := n.(*ast.FuncLit); ok && lit.Body != body {
					return false // (its own body is visited on its own)
				}
				stmt, ok := n.(*ast.ExprStmt)
				if !ok {
					return true
				}
				wg := in.waitGroupCall(stmt.X, "Wait")
				if wg == nil {
					return true
				}
				// the literals of go statements before the Wait that end
				// with wg.Done()
				var done []*ast.FuncLit
				ast.Inspect(body, func(m ast.Node) bool {
					g, ok := m.(*ast.GoStmt)
					if !ok || g.Pos() >= stmt.Pos() {
						return true
					}
					if lit, ok := g.Call.Fun.(*ast.FuncLit); ok && in.endsWithDone(lit, wg) {
						done = append(done, lit)
					}
					return true
				})
				var after []string
				var vars []*types.Var
				for v := range in.atomicSites {
					vars = append(vars, v)
				}
				sort.Slice(vars, func(i, j int) bool { return vars[i].Pos() < vars[j].Pos() })
				for _, v := range vars {
					if !in.atomicGlobals[v] && !in.atomicLocals[v] {
						continue
					}
					all := true
					for _, site := range in.atomicSites[v] {
						inside := false
						for _, lit := range done {
							inside = inside || site >= lit.Pos() && site < lit.End()
						}
						all = all && inside
					}
					if all && len(done) > 0 {
						after = append(after, "cprover.AtomicDone(&"+v.Name()+")")
					}
				}
				if len(after) > 0 {
					edits = append(edits, inferEdit{File: file,
						Offset: in.fset.Position(stmt.Pos()).Offset, After: after})
				}
				return true
			})
		}
	}
	return edits
}

// waitGroupCall returns the WaitGroup variable of e if it is wg.<name>().
func (in *inferrer) waitGroupCall(e ast.Expr, name string) types.Object {
	c, ok := ast.Unparen(e).(*ast.CallExpr)
	if !ok {
		return nil
	}
	sel, ok := c.Fun.(*ast.SelectorExpr)
	if !ok || sel.Sel.Name != name {
		return nil
	}
	id, ok := ast.Unparen(sel.X).(*ast.Ident)
	if !ok {
		return nil
	}
	v := in.info.Uses[id]
	if v == nil || !isWaitGroup(v.Type()) {
		return nil
	}
	return v
}

// endsWithDone reports whether lit defers wg.Done() or calls it last.
func (in *inferrer) endsWithDone(lit *ast.FuncLit, wg types.Object) bool {
	list := lit.Body.List
	for _, s := range list {
		if d, ok := s.(*ast.DeferStmt); ok && in.waitGroupCall(d.Call, "Done") == wg {
			return true
		}
	}
	if len(list) > 0 {
		if e, ok := list[len(list)-1].(*ast.ExprStmt); ok {
			return in.waitGroupCall(e.X, "Done") == wg
		}
	}
	return false
}

// source is the generated source of package pkg.
func (in *inferrer) source(sources map[string]*bytes.Buffer, pkg *types.Package) *bytes.Buffer {
	buf := sources[pkg.Path()]
	if buf == nil {
		buf = &bytes.Buffer{}
		fmt.Fprintf(buf, "package %s\n\nimport \"cprover\"\n", pkg.Name())
		sources[pkg.Path()] = buf
	}
	return buf
}

// mergeEdits merges the edits of the same statement.
func mergeEdits(edits []inferEdit) []inferEdit {
	type key struct {
		file   string
		offset int
	}
	index := map[key]int{}
	var out []inferEdit
	for _, e := range edits {
		k := key{e.File, e.Offset}
		if i, ok := index[k]; ok {
			out[i].Calls = append(out[i].Calls, e.Calls...)
			out[i].Before = append(out[i].Before, e.Before...)
			out[i].After = append(out[i].After, e.After...)
			continue
		}
		index[k] = len(out)
		out = append(out, e)
	}
	return out
}

// The channels whose element type is a pointer: whether every send of
// such a channel sends a variable that the sender does not use afterwards
// (a transfer), and one that is not nil.
type chanFacts struct {
	transfers, nonNil bool
}

// channels infers channel invariants and transfers of ownership: at each
// make(chan E) assigned to a variable, the invariant (v != nil if every
// send of a channel of E sends a value allocated where its variable is
// declared, cprover.OwnedBy(v, ch) if every send is a transfer); before
// the transfers, cprover.GiveTo; after a receive into a variable,
// cprover.TakeFrom.
func (in *inferrer) channels() []inferEdit {
	facts := map[string]*chanFacts{} // by element type
	elem := func(ch ast.Expr) (types.Type, bool) {
		tv, ok := in.info.Types[ch]
		if !ok {
			return nil, false
		}
		c, ok := tv.Type.Underlying().(*types.Chan)
		if !ok {
			return nil, false
		}
		if _, ptr := c.Elem().(*types.Pointer); !ptr {
			return nil, false
		}
		return c.Elem(), true
	}
	factsOf := func(t types.Type) *chanFacts {
		k := types.TypeString(t, nil)
		if facts[k] == nil {
			facts[k] = &chanFacts{transfers: true, nonNil: true}
		}
		return facts[k]
	}
	type send struct {
		file *ast.File
		stmt *ast.SendStmt
		v    types.Object
	}
	var sends []send
	for _, f := range in.files {
		for _, d := range f.Decls {
			fd, ok := d.(*ast.FuncDecl)
			if !ok || fd.Body == nil {
				continue
			}
			// the variables allocated where they are declared and never
			// assigned again, and the uses of variables
			allocated := map[types.Object]bool{}
			assigned := map[types.Object]int{}
			var uses []*ast.Ident
			var loops []ast.Node
			ast.Inspect(fd.Body, func(n ast.Node) bool {
				switch x := n.(type) {
				case *ast.AssignStmt:
					for i, l := range x.Lhs {
						id, ok := l.(*ast.Ident)
						if !ok {
							continue
						}
						obj := in.info.Defs[id]
						if obj == nil {
							obj = in.info.Uses[id]
						}
						assigned[obj]++
						if len(x.Lhs) == len(x.Rhs) && isAllocation(x.Rhs[i]) {
							allocated[obj] = true
						}
					}
				case *ast.Ident:
					uses = append(uses, x)
				case *ast.ForStmt, *ast.RangeStmt:
					loops = append(loops, x)
				}
				return true
			})
			ast.Inspect(fd.Body, func(n ast.Node) bool {
				x, ok := n.(*ast.SendStmt)
				if !ok {
					return true
				}
				t, ok := elem(x.Chan)
				if !ok {
					return true
				}
				cf := factsOf(t)
				id, isVar := ast.Unparen(x.Value).(*ast.Ident)
				var v types.Object
				if isVar {
					v = in.info.Uses[id]
				}
				if v == nil || isGlobal(v) || !pure(x.Chan) {
					cf.transfers = false
					if !isAllocation(x.Value) {
						cf.nonNil = false
					}
					return true
				}
				if !allocated[v] || assigned[v] != 1 {
					cf.nonNil = false
				}
				// a transfer: no use after the send, nor before it in a
				// loop around it that the variable is declared outside of
				for _, u := range uses {
					if in.info.Uses[u] != v || u == id {
						continue
					}
					if u.Pos() > x.Pos() {
						cf.transfers = false
					}
					for _, l := range loops {
						if l.Pos() <= x.Pos() && x.Pos() < l.End() &&
							l.Pos() <= u.Pos() && u.Pos() < l.End() &&
							!(l.Pos() <= v.Pos() && v.Pos() < l.End()) {
							cf.transfers = false
						}
					}
				}
				sends = append(sends, send{f, x, v})
				return true
			})
		}
	}
	var edits []inferEdit
	position := func(f *ast.File, n ast.Node) (string, int) {
		return in.fset.Position(f.Pos()).Filename, in.fset.Position(n.Pos()).Offset
	}
	for _, sd := range sends {
		t, _ := elem(sd.stmt.Chan)
		if !factsOf(t).transfers {
			continue
		}
		file, offset := position(sd.file, sd.stmt)
		edits = append(edits, inferEdit{File: file, Offset: offset,
			Before: []string{fmt.Sprintf("cprover.GiveTo(%s, %s)",
				sd.v.Name(), render(in.fset, sd.stmt.Chan))}})
	}
	for _, f := range in.files {
		ast.Inspect(f, func(n ast.Node) bool {
			x, ok := n.(*ast.AssignStmt)
			if !ok || len(x.Rhs) != 1 || len(x.Lhs) == 0 {
				return true
			}
			id, ok := x.Lhs[0].(*ast.Ident)
			if !ok || id.Name == "_" {
				return true
			}
			file, offset := position(f, x)
			// make(chan E, ...): the invariant
			if call, ok := x.Rhs[0].(*ast.CallExpr); ok && len(x.Lhs) == 1 {
				if fn, ok := call.Fun.(*ast.Ident); ok && fn.Name == "make" &&
					len(call.Args) > 0 {
					t, ok := elem(x.Rhs[0])
					ct, isChan := call.Args[0].(*ast.ChanType)
					if !ok || !isChan {
						return true
					}
					cf := factsOf(t)
					var cands []string
					if cf.nonNil {
						cands = append(cands, "v != nil")
					}
					if cf.transfers {
						cands = append(cands, "cprover.OwnedBy(v, "+id.Name+")")
					}
					if len(cands) > 0 {
						edits = append(edits, inferEdit{File: file, Offset: offset,
							After: []string{fmt.Sprintf(
								"cprover.ChanInvariant(%s, func(v %s) bool { return %s })",
								id.Name, render(in.fset, ct.Value), strings.Join(cands, " && "))}})
					}
					return true
				}
			}
			// v := <-ch: the receiver takes the object
			if u, ok := x.Rhs[0].(*ast.UnaryExpr); ok && u.Op == token.ARROW && pure(u.X) {
				t, ok := elem(u.X)
				if !ok || !factsOf(t).transfers {
					return true
				}
				edits = append(edits, inferEdit{File: file, Offset: offset,
					After: []string{fmt.Sprintf("if %s != nil {\n\tcprover.TakeFrom(%s, %s)\n}",
						id.Name, id.Name, render(in.fset, u.X))}})
			}
			return true
		})
	}
	return edits
}

// pure reports whether e is a variable or a selection of fields of one.
func pure(e ast.Expr) bool {
	switch x := e.(type) {
	case *ast.Ident:
		return true
	case *ast.SelectorExpr:
		return pure(x.X)
	case *ast.ParenExpr:
		return pure(x.X)
	}
	return false
}

func render(fset *token.FileSet, e ast.Node) string {
	var buf bytes.Buffer
	printer.Fprint(&buf, fset, e)
	return buf.String()
}

// meet is the entry lockset of method fn from its calls.
func (in *inferrer) meet(fn *types.Func) *entryLocks {
	calls := in.calls[fn]
	if len(calls) == 0 {
		// called from outside the program (or not at all): no lock
		return &entryLocks{mutexes: map[*types.Var]bool{}}
	}
	result := &entryLocks{top: true, construction: true}
	for _, c := range calls {
		if c.construction {
			continue
		}
		result.construction = false
		if result.top {
			result.top = false
			result.mutexes = map[*types.Var]bool{}
			for mu := range c.mutexes {
				result.mutexes[mu] = true
			}
			continue
		}
		for mu := range result.mutexes {
			if !c.mutexes[mu] {
				delete(result.mutexes, mu)
			}
		}
	}
	if result.construction {
		result.top = false
		result.mutexes = map[*types.Var]bool{}
	}
	return result
}

// The state of the analysis of a function.
type funcState struct {
	// the variables of objects under construction, until they escape: at
	// the first go statement that refers to them (escape), or anywhere in
	// a loop with such a go statement (loops)
	fresh  map[types.Object]bool
	escape map[types.Object]token.Pos
	loops  []ast.Node
	init   bool // an init function (package initialisation)
}

// isFresh reports whether the object of v is under construction at pos.
func (fs *funcState) isFresh(v types.Object, pos token.Pos) bool {
	if !fs.fresh[v] {
		return false
	}
	at, escapes := fs.escape[v]
	if !escapes {
		return true
	}
	if pos >= at {
		return false
	}
	for _, l := range fs.loops {
		if l.Pos() <= at && at < l.End() {
			return false
		}
	}
	return true
}

// function analyses fd.
func (in *inferrer) function(fd *ast.FuncDecl) {
	locks := lockSet{}
	fs := &funcState{fresh: map[types.Object]bool{}, escape: map[types.Object]token.Pos{},
		init: fd.Recv == nil && fd.Name.Name == "init"}
	// where variables escape to goroutines (go statements that refer to
	// them, or send them)
	ast.Inspect(fd.Body, func(n ast.Node) bool {
		var pos token.Pos
		var node ast.Node
		switch x := n.(type) {
		case *ast.GoStmt:
			pos, node = x.Pos(), x.Call
		case *ast.SendStmt:
			pos, node = x.Pos(), x.Value
		default:
			return true
		}
		ast.Inspect(node, func(m ast.Node) bool {
			if id, ok := m.(*ast.Ident); ok {
				if v := in.info.Uses[id]; v != nil {
					if at, ok := fs.escape[v]; !ok || pos < at {
						fs.escape[v] = pos
					}
				}
			}
			return true
		})
		return true
	})
	if fn, ok := in.info.Defs[fd.Name].(*types.Func); ok && fd.Recv != nil &&
		len(fd.Recv.List) == 1 && len(fd.Recv.List[0].Names) == 1 {
		recv := in.info.Defs[fd.Recv.List[0].Names[0]]
		e := in.entry[fn]
		if e != nil && recv != nil {
			if e.construction {
				fs.fresh[recv] = true
			} else if lt := in.types[derefNamed(recv.Type())]; lt != nil {
				for _, mu := range lt.mutexes {
					if e.top || e.mutexes[mu] {
						locks[lockKey{recv, mu}] = true
					}
				}
			}
		}
	}
	in.block(fd.Body.List, locks, fs)
}

// mutexOp returns the lock and the operation of a call x.mu.Lock() or
// x.mu.Unlock().
func (in *inferrer) mutexOp(e ast.Expr) (lockKey, string, bool) {
	call, ok := e.(*ast.CallExpr)
	if !ok {
		return lockKey{}, "", false
	}
	sel, ok := call.Fun.(*ast.SelectorExpr)
	if !ok {
		return lockKey{}, "", false
	}
	op, ok := lockOps[sel.Sel.Name]
	if !ok {
		return lockKey{}, "", false
	}
	inner, ok := ast.Unparen(sel.X).(*ast.SelectorExpr)
	if !ok {
		return lockKey{}, "", false
	}
	x, ok := ast.Unparen(inner.X).(*ast.Ident)
	if !ok {
		return lockKey{}, "", false
	}
	v := in.info.Uses[x]
	field, ok := in.info.Uses[inner.Sel].(*types.Var)
	if v == nil || !ok || !isMutex(field.Type()) {
		return lockKey{}, "", false
	}
	return lockKey{v, field}, op, true
}

// The operations of mutexes for the lockset analysis: the read lock of a
// RWMutex protects as its lock (a write with the read lock only is
// reported by the ownership checks).
var lockOps = map[string]string{"Lock": "Lock", "Unlock": "Unlock",
	"RLock": "Lock", "RUnlock": "Unlock"}

// globalMutexOp returns the mutex and the operation of mu.Lock() or
// mu.Unlock() for a package-level mutex mu.
func (in *inferrer) globalMutexOp(e ast.Expr) (*types.Var, string, bool) {
	call, ok := e.(*ast.CallExpr)
	if !ok {
		return nil, "", false
	}
	sel, ok := call.Fun.(*ast.SelectorExpr)
	if !ok {
		return nil, "", false
	}
	op, ok := lockOps[sel.Sel.Name]
	if !ok {
		return nil, "", false
	}
	x, ok := ast.Unparen(sel.X).(*ast.Ident)
	if !ok {
		return nil, "", false
	}
	v, ok := in.info.Uses[x].(*types.Var)
	if !ok || !isGlobal(v) || !isMutex(v.Type()) {
		return nil, "", false
	}
	return v, op, true
}

func (in *inferrer) block(list []ast.Stmt, locks lockSet, fs *funcState) lockSet {
	for _, s := range list {
		locks = in.stmt(s, locks, fs)
	}
	return locks
}

func (in *inferrer) stmt(s ast.Stmt, locks lockSet, fs *funcState) lockSet {
	switch x := s.(type) {
	case *ast.ExprStmt:
		if mu, op, ok := in.globalMutexOp(x.X); ok {
			locks = locks.copy()
			if op == "Lock" {
				locks[lockKey{nil, mu}] = true
			} else {
				delete(locks, lockKey{nil, mu})
			}
			return locks
		}
		if k, op, ok := in.mutexOp(x.X); ok {
			locks = locks.copy()
			if op == "Lock" {
				locks[k] = true
			} else {
				delete(locks, k)
			}
			return locks
		}
		in.expr(x.X, locks, fs, false)
	case *ast.DeferStmt:
		if _, op, ok := in.mutexOp(x.Call); ok && op == "Unlock" {
			return locks // held until the function returns
		}
		if _, op, ok := in.globalMutexOp(x.Call); ok && op == "Unlock" {
			return locks
		}
		in.expr(x.Call, lockSet{}, fs, false)
	case *ast.AssignStmt:
		for _, r := range x.Rhs {
			in.expr(r, locks, fs, false)
		}
		for _, l := range x.Lhs {
			in.expr(l, locks, fs, true)
		}
		// x := new(T), x := &T{...}: under construction
		if len(x.Lhs) == len(x.Rhs) {
			for i, l := range x.Lhs {
				id, ok := l.(*ast.Ident)
				if !ok {
					continue
				}
				obj := in.info.Defs[id]
				if obj == nil {
					obj = in.info.Uses[id]
				}
				if obj != nil && isAllocation(x.Rhs[i]) {
					fs.fresh[obj] = true
				}
			}
		}
	case *ast.IncDecStmt:
		in.expr(x.X, locks, fs, true)
	case *ast.DeclStmt:
		ast.Inspect(x, func(n ast.Node) bool {
			if e, ok := n.(ast.Expr); ok {
				in.expr(e, locks, fs, false)
				return false
			}
			return true
		})
	case *ast.ReturnStmt:
		for _, r := range x.Results {
			in.expr(r, locks, fs, false)
		}
	case *ast.BlockStmt:
		return in.block(x.List, locks, fs)
	case *ast.IfStmt:
		if x.Init != nil {
			locks = in.stmt(x.Init, locks, fs)
		}
		in.expr(x.Cond, locks, fs, false)
		then := in.block(x.Body.List, locks.copy(), fs)
		other := locks
		if x.Else != nil {
			other = in.stmt(x.Else, locks.copy(), fs)
		}
		return then.intersect(other)
	case *ast.ForStmt:
		fs.loops = append(fs.loops, x)
		defer func() { fs.loops = fs.loops[:len(fs.loops)-1] }()
		if x.Init != nil {
			locks = in.stmt(x.Init, locks, fs)
		}
		if x.Cond != nil {
			in.expr(x.Cond, locks, fs, false)
		}
		body := in.block(x.Body.List, locks.copy(), fs)
		if x.Post != nil {
			body = in.stmt(x.Post, body, fs)
		}
		return locks.intersect(body)
	case *ast.RangeStmt:
		fs.loops = append(fs.loops, x)
		defer func() { fs.loops = fs.loops[:len(fs.loops)-1] }()
		in.expr(x.X, locks, fs, false)
		body := in.block(x.Body.List, locks.copy(), fs)
		return locks.intersect(body)
	case *ast.SwitchStmt:
		if x.Init != nil {
			locks = in.stmt(x.Init, locks, fs)
		}
		if x.Tag != nil {
			in.expr(x.Tag, locks, fs, false)
		}
		return in.clauses(x.Body, locks, fs)
	case *ast.TypeSwitchStmt:
		if x.Init != nil {
			locks = in.stmt(x.Init, locks, fs)
		}
		in.stmt(x.Assign, locks, fs)
		return in.clauses(x.Body, locks, fs)
	case *ast.SelectStmt:
		return in.clauses(x.Body, locks, fs)
	case *ast.LabeledStmt:
		return in.stmt(x.Stmt, locks, fs)
	case *ast.GoStmt:
		in.expr(x.Call, lockSet{}, fs, false)
	case *ast.SendStmt:
		in.expr(x.Chan, locks, fs, false)
		in.expr(x.Value, locks, fs, false)
	}
	return locks
}

func (in *inferrer) clauses(body *ast.BlockStmt, locks lockSet, fs *funcState) lockSet {
	result := locks
	for _, c := range body.List {
		var list []ast.Stmt
		switch cc := c.(type) {
		case *ast.CaseClause:
			for _, e := range cc.List {
				in.expr(e, locks, fs, false)
			}
			list = cc.Body
		case *ast.CommClause:
			if cc.Comm != nil {
				in.stmt(cc.Comm, locks, fs)
			}
			list = cc.Body
		}
		result = result.intersect(in.block(list, locks.copy(), fs))
	}
	return result
}

func isAllocation(e ast.Expr) bool {
	switch x := ast.Unparen(e).(type) {
	case *ast.CallExpr:
		if id, ok := x.Fun.(*ast.Ident); ok && id.Name == "new" {
			return true
		}
	case *ast.UnaryExpr:
		if x.Op == token.AND {
			_, ok := ast.Unparen(x.X).(*ast.CompositeLit)
			return ok
		}
	}
	return false
}

// expr records the accesses and the method calls in e (write: e is
// written).
func (in *inferrer) expr(e ast.Expr, locks lockSet, fs *funcState, write bool) {
	if e == nil {
		return
	}
	switch x := e.(type) {
	case *ast.Ident:
		if v, ok := in.info.Uses[x].(*types.Var); ok && isGlobal(v) &&
			!isMutex(v.Type()) && !fs.init {
			if in.globalHeld[v] == nil {
				in.globalHeld[v] = map[*types.Var]int{}
			}
			for k := range locks {
				if k.v == nil {
					in.globalHeld[v][k.mu]++
				}
			}
			if write {
				in.globalWrites[v] = true
			}
		}
		return
	case *ast.FuncLit:
		// a closure may run anywhere: without the locks
		in.block(x.Body.List, lockSet{}, fs)
		return
	case *ast.UnaryExpr:
		in.expr(x.X, locks, fs, x.Op == token.AND || write)
		return
	case *ast.ParenExpr:
		in.expr(x.X, locks, fs, write)
		return
	case *ast.BinaryExpr:
		in.comparison(x)
		in.expr(x.X, locks, fs, false)
		in.expr(x.Y, locks, fs, false)
		return
	case *ast.CallExpr:
		if sel, ok := x.Fun.(*ast.SelectorExpr); ok {
			if s := in.info.Selections[sel]; s != nil && s.Kind() == types.MethodVal {
				fn := s.Obj().(*types.Func)
				// a pointer method of a field writes it
				ptr := false
				if sig, ok := fn.Type().(*types.Signature); ok && sig.Recv() != nil {
					_, ptr = sig.Recv().Type().(*types.Pointer)
				}
				in.expr(sel.X, locks, fs, ptr)
				if id, ok := ast.Unparen(sel.X).(*ast.Ident); ok {
					in.call(fn, in.info.Uses[id], locks, fs, x.Pos())
				}
				for _, a := range x.Args {
					in.expr(a, locks, fs, false)
				}
				return
			}
		}
		in.expr(x.Fun, locks, fs, false)
		for _, a := range x.Args {
			in.expr(a, locks, fs, false)
		}
		return
	case *ast.SelectorExpr:
		in.access(x, locks, fs, write)
		in.expr(x.X, locks, fs, false)
		return
	case *ast.IndexExpr:
		in.expr(x.X, locks, fs, write)
		in.expr(x.Index, locks, fs, false)
		return
	case *ast.StarExpr:
		in.expr(x.X, locks, fs, false)
		return
	}
	ast.Inspect(e, func(n ast.Node) bool {
		if n == e {
			return true
		}
		if sub, ok := n.(ast.Expr); ok {
			in.expr(sub, locks, fs, false)
			return false
		}
		return true
	})
}

// call records a call of method fn on the object of variable v.
func (in *inferrer) call(fn *types.Func, v types.Object, locks lockSet,
	fs *funcState, pos token.Pos) {
	if v == nil || in.entry[fn] == nil {
		return
	}
	c := entryLocks{mutexes: map[*types.Var]bool{}}
	if fs.isFresh(v, pos) {
		c.construction = true
	}
	for k := range locks {
		if k.v == v {
			c.mutexes[k.mu] = true
		}
	}
	in.calls[fn] = append(in.calls[fn], c)
}

// access records x.f, a field of a locked type through a variable.
func (in *inferrer) access(x *ast.SelectorExpr, locks lockSet, fs *funcState, write bool) {
	s := in.info.Selections[x]
	if s == nil || s.Kind() != types.FieldVal || len(s.Index()) != 1 {
		return
	}
	id, ok := ast.Unparen(x.X).(*ast.Ident)
	if !ok {
		return
	}
	v := in.info.Uses[id]
	lt := in.types[derefNamed(s.Recv())]
	if v == nil || lt == nil || fs.isFresh(v, x.Pos()) {
		return
	}
	field := s.Obj().(*types.Var)
	if lt.held[field] == nil {
		lt.held[field] = map[*types.Var]int{}
	}
	for k := range locks {
		if k.v == v {
			lt.held[field][k.mu]++
		}
	}
	if write {
		lt.writes[field] = true
	}
}

// comparison records x.a op x.b (or with a constant) for a locked type.
func (in *inferrer) comparison(b *ast.BinaryExpr) {
	switch b.Op {
	case token.LSS, token.LEQ, token.GTR, token.GEQ:
	default:
		return
	}
	var v types.Object
	var named *types.Named
	ok := true
	for _, side := range []ast.Expr{b.X, b.Y} {
		if tv, isConst := in.info.Types[side]; isConst && tv.Value != nil {
			continue
		}
		root, path := in.fieldPath(side)
		if root == nil || path == 0 || (v != nil && root != v) {
			ok = false
			break
		}
		v = root
		named = derefNamed(root.Type())
	}
	if !ok || v == nil || in.types[named] == nil {
		in.globalComparison(b)
		return
	}
	in.comparisons[named] = append(in.comparisons[named], b)
	in.compVar[b] = v
}

// globalComparison records a comparison between package-level variables
// and constants.
func (in *inferrer) globalComparison(b *ast.BinaryExpr) {
	globals := 0
	for _, side := range []ast.Expr{b.X, b.Y} {
		if tv, isConst := in.info.Types[side]; isConst && tv.Value != nil {
			continue
		}
		id, ok := ast.Unparen(side).(*ast.Ident)
		if !ok {
			return
		}
		if v, ok := in.info.Uses[id].(*types.Var); !ok || !isGlobal(v) {
			return
		}
		globals++
	}
	if globals > 0 {
		in.globalComps = append(in.globalComps, b)
	}
}

// globals generates, per package, an init function with the lock
// invariants of the package-level mutexes that protect package-level
// variables of the same package (at most 4 per mutex).
func (in *inferrer) globals(sources map[string]*bytes.Buffer, drop map[string]bool) {
	protected := map[*types.Var][]*types.Var{}
	var mutexes []*types.Var
	for v, held := range in.globalHeld {
		if !in.globalWrites[v] || in.atomicGlobals[v] {
			continue
		}
		var best *types.Var
		for mu, n := range held {
			if mu.Pkg() == v.Pkg() && (best == nil || n > held[best]) {
				best = mu
			}
		}
		if best == nil {
			continue
		}
		if protected[best] == nil {
			mutexes = append(mutexes, best)
		}
		protected[best] = append(protected[best], v)
	}
	sort.Slice(mutexes, func(i, j int) bool { return mutexes[i].Pos() < mutexes[j].Pos() })
	for _, mu := range mutexes {
		vars := protected[mu]
		sort.Slice(vars, func(i, j int) bool { return vars[i].Pos() < vars[j].Pos() })
		if len(vars) > 4 {
			vars = vars[:4]
		}
		names := map[string]bool{}
		for _, v := range vars {
			names[v.Name()] = true
		}
		var candidates []string
		seen := map[string]bool{}
		for _, b := range in.globalComps {
			x, y := render(in.fset, b.X), render(in.fset, b.Y)
			if !names[x] && !names[y] {
				continue
			}
			for _, op := range []string{"<=", ">="} {
				c := x + " " + op + " " + y
				if !seen[c] && !drop[c] {
					seen[c] = true
					candidates = append(candidates, c)
				}
			}
		}
		pkg := mu.Pkg()
		buf := sources[pkg.Path()]
		if buf == nil {
			buf = &bytes.Buffer{}
			fmt.Fprintf(buf, "package %s\n\nimport \"cprover\"\n", pkg.Name())
			sources[pkg.Path()] = buf
		}
		fmt.Fprintf(buf, "\n// The lock invariant of %s (inferred by cbmc-go-helper -infer).\n", mu.Name())
		fmt.Fprintf(buf, "func init() {\n\tcprover.LockInvariantCheck(&%s, func() {\n", mu.Name())
		for _, c := range candidates {
			fmt.Fprintf(buf, "\t\tcprover.Assert(!cprover.Candidate(%q) || (%s), %q)\n",
				c, c, "candidate invariant: "+c)
		}
		fmt.Fprintf(buf, "\t})\n\tcprover.LockInvariant(&%s, func() bool {\n\t\treturn true", mu.Name())
		for _, c := range candidates {
			fmt.Fprintf(buf, " &&\n\t\t\t(!cprover.Candidate(%q) || (%s))", c, c)
		}
		fmt.Fprintf(buf, "\n\t}")
		for _, v := range vars {
			fmt.Fprintf(buf, ", &%s", v.Name())
		}
		fmt.Fprintf(buf, ")\n}\n")
	}
}

// fieldPath returns the variable of x.f.g... and the number of selections.
func (in *inferrer) fieldPath(e ast.Expr) (types.Object, int) {
	switch x := ast.Unparen(e).(type) {
	case *ast.Ident:
		if v, ok := in.info.Uses[x].(*types.Var); ok {
			return v, 0
		}
	case *ast.SelectorExpr:
		if s := in.info.Selections[x]; s != nil && s.Kind() == types.FieldVal {
			root, n := in.fieldPath(x.X)
			return root, n + 1
		}
	}
	return nil, 0
}

// publication writes the publication function of lt and its candidate
// invariants.
func (in *inferrer) publication(buf *bytes.Buffer, lt *lockedType, drop map[string]bool) {
	name := lt.named.Obj().Name()
	var candidates []string
	seen := map[string]bool{}
	addCandidate := func(c string) {
		if !seen[c] && !drop[c] && len(candidates) < 64 {
			seen[c] = true
			candidates = append(candidates, c)
		}
	}
	// enumerations: the constants of a protected field's named integer
	// type, declared in its package
	type enum struct {
		field  string
		consts []string
	}
	var enums []enum
	for _, f := range lt.protected {
		n, ok := f.Type().(*types.Named)
		if !ok || n.Obj().Pkg() != lt.named.Obj().Pkg() {
			continue
		}
		if b, ok := n.Underlying().(*types.Basic); !ok || b.Info()&types.IsInteger == 0 {
			continue
		}
		scope := n.Obj().Pkg().Scope()
		type cv struct {
			name string
			v    constant.Value
		}
		var cs []cv
		for _, nm := range scope.Names() {
			if c, ok := scope.Lookup(nm).(*types.Const); ok && types.Identical(c.Type(), n) {
				cs = append(cs, cv{nm, c.Val()})
			}
		}
		if len(cs) == 0 {
			continue
		}
		sort.Slice(cs, func(i, j int) bool {
			return constant.Compare(cs[i].v, token.LSS, cs[j].v)
		})
		addCandidate(fmt.Sprintf("p.%s >= %s && p.%s <= %s", f.Name(),
			cs[0].name, f.Name(), cs[len(cs)-1].name))
		e := enum{field: f.Name()}
		for _, c := range cs {
			e.consts = append(e.consts, c.name)
		}
		enums = append(enums, e)
	}
	// comparisons of the program, as <= and >=
	var atoms []string
	for _, b := range in.comparisons[lt.named] {
		v := in.compVar[b]
		x := renameVar(in.fset, b.X, v, in.info)
		y := renameVar(in.fset, b.Y, v, in.info)
		if !strings.Contains(x+y, "p.") {
			continue
		}
		mentions := false
		for _, f := range lt.protected {
			if strings.Contains(x+" "+y, "p."+f.Name()) {
				mentions = true
			}
		}
		if !mentions {
			continue
		}
		for _, op := range []string{"<=", ">="} {
			a := x + " " + op + " " + y
			if !seen["atom "+a] {
				seen["atom "+a] = true
				atoms = append(atoms, a)
			}
		}
	}
	for _, a := range atoms {
		addCandidate(a)
		for _, e := range enums {
			for _, c := range e.consts {
				addCandidate(fmt.Sprintf("p.%s != %s || %s", e.field, c, a))
			}
		}
	}
	// The field paths of the candidates, read once into variables (each
	// read of p.f checks that p is not nil).
	pathRe := regexp.MustCompile(`\bp(\.[A-Za-z_][A-Za-z0-9_]*)+`)
	var paths []string
	vars := map[string]string{}
	for _, c := range candidates {
		for _, m := range pathRe.FindAllString(c, -1) {
			if _, ok := vars[m]; !ok {
				vars[m] = fmt.Sprintf("v%d", len(paths))
				paths = append(paths, m)
			}
		}
	}
	locals := func() string {
		var b strings.Builder
		for _, path := range paths {
			fmt.Fprintf(&b, "\t\t%s := %s\n", vars[path], path)
		}
		return b.String()
	}
	withLocals := func(c string) string {
		return pathRe.ReplaceAllStringFunc(c, func(m string) string { return vars[m] })
	}
	fmt.Fprintf(buf, "\n// CbmcPublish%s publishes *p (inferred by cbmc-go-helper -infer).\n", name)
	fmt.Fprintf(buf, "func CbmcPublish%s(p *%s) {\n\tif !cprover.Owned(p) {\n\t\treturn\n\t}\n", name, name)
	fmt.Fprintf(buf, "\tcprover.LockInvariantCheck(&p.%s, func() {\n%s", lt.mutex.Name(), locals())
	for _, c := range candidates {
		fmt.Fprintf(buf, "\t\tcprover.Assert(!cprover.Candidate(%q) || (%s), %q)\n",
			c, withLocals(c), "candidate invariant: "+c)
	}
	fmt.Fprintf(buf, "\t})\n\tcprover.LockInvariant(&p.%s, func() bool {\n%s\t\treturn true",
		lt.mutex.Name(), locals())
	for _, c := range candidates {
		fmt.Fprintf(buf, " &&\n\t\t\t(!cprover.Candidate(%q) || (%s))", c, withLocals(c))
	}
	fmt.Fprintf(buf, "\n\t}")
	for _, f := range lt.protected {
		fmt.Fprintf(buf, ", &p.%s", f.Name())
	}
	fmt.Fprintf(buf, ")\n")
	for _, f := range in.atomicFields[lt.named] {
		fmt.Fprintf(buf, "\tcprover.Atomic(&p.%s)\n", f.Name())
	}
	fmt.Fprintf(buf, "\tcprover.Freeze(p)\n}\n")
}

// renameVar renders e with variable v as p, if e is a field path of v
// or a constant (rendered as is).
func renameVar(fset *token.FileSet, e ast.Expr, v types.Object, info *types.Info) string {
	s := render(fset, e)
	root := e
	for {
		if sel, ok := ast.Unparen(root).(*ast.SelectorExpr); ok {
			root = sel.X
			continue
		}
		break
	}
	if id, ok := ast.Unparen(root).(*ast.Ident); ok && info.Uses[id] == v {
		return "p" + strings.TrimPrefix(s, id.Name)
	}
	return s
}

// applyInferredEdits inserts the calls of edits (of file name, of the
// package pkgPath) before the go statements of f.
func applyInferredEdits(fset *token.FileSet, f *ast.File, name, pkgPath string,
	inf *inferred) error {
	for _, edit := range inf.Edits {
		if edit.File != name {
			continue
		}
		var target ast.Stmt
		var list *[]ast.Stmt
		ast.Inspect(f, func(n ast.Node) bool {
			var stmts *[]ast.Stmt
			switch x := n.(type) {
			case *ast.BlockStmt:
				stmts = &x.List
			case *ast.CaseClause:
				stmts = &x.Body
			case *ast.CommClause:
				stmts = &x.Body
			}
			if stmts != nil {
				for _, s := range *stmts {
					if fset.Position(s.Pos()).Offset == edit.Offset {
						target, list = s, stmts
					}
				}
			}
			return true
		})
		if target == nil {
			return fmt.Errorf("%s: no statement at offset %d", name, edit.Offset)
		}
		var before, after strings.Builder
		for _, c := range edit.Calls {
			qualifier := ""
			if c.Path != pkgPath {
				qualifier = importName(f, c.Path) + "."
			}
			fmt.Fprintf(&before, "%s%s(%s)\n", qualifier, c.Func, c.Arg)
		}
		cprover := func(text string) string {
			if !strings.Contains(text, "cprover.") {
				return text
			}
			return strings.ReplaceAll(text, "cprover.", importName(f, cproverPath)+".")
		}
		for _, t := range edit.Before {
			before.WriteString(cprover(t) + "\n")
		}
		for _, t := range edit.After {
			after.WriteString(cprover(t) + "\n")
		}
		parse := func(text string) ([]ast.Stmt, error) {
			if text == "" {
				return nil, nil
			}
			return parseStmtAt(fset, text, fset.Position(target.Pos()))
		}
		first, err := parse(before.String())
		if err != nil {
			return err
		}
		last, err := parse(after.String())
		if err != nil {
			return err
		}
		var out []ast.Stmt
		for _, s := range *list {
			if s == target {
				out = append(out, first...)
				out = append(out, s)
				out = append(out, last...)
				continue
			}
			out = append(out, s)
		}
		*list = out
	}
	return nil
}

// importName is the name under which f imports path, adding the import
// if needed.
func importName(f *ast.File, path string) string {
	for _, imp := range f.Imports {
		if strings.Trim(imp.Path.Value, `"`) == path {
			if imp.Name != nil {
				return imp.Name.Name
			}
			return path[strings.LastIndex(path, "/")+1:]
		}
	}
	name := fmt.Sprintf("cbmcinfer%d", len(f.Imports))
	spec := &ast.ImportSpec{Name: ast.NewIdent(name),
		Path: &ast.BasicLit{Kind: token.STRING, Value: fmt.Sprintf("%q", path)}}
	f.Imports = append(f.Imports, spec)
	f.Decls = append([]ast.Decl{&ast.GenDecl{Tok: token.IMPORT,
		Specs: []ast.Spec{spec}}}, f.Decls...)
	return name
}

func (inf *inferred) generatedFor(path string) (generatedFile, bool) {
	if inf == nil {
		return generatedFile{}, false
	}
	g, ok := inf.Generated[path]
	return g, ok
}

// The files of the user packages (not of the models, nor of the runtime).
func userFiles(ld *loader, mainFiles []*ast.File) []*ast.File {
	files := append([]*ast.File(nil), mainFiles...)
	for _, sp := range ld.order {
		// the packages of the main module and of other modules (whose
		// first path element is a domain name), not the models
		first := strings.SplitN(sp.path, "/", 2)[0]
		user := (ld.modPath != "" && (sp.path == ld.modPath ||
			strings.HasPrefix(sp.path, ld.modPath+"/"))) ||
			strings.Contains(first, ".")
		if !user || sp.path == runtimePath ||
			strings.HasPrefix(sp.path, modelPrefix) ||
			sp.path == mainFilesPath(mainFiles) {
			continue
		}
		files = append(files, sp.files...)
	}
	return files
}

func mainFilesPath(files []*ast.File) string {
	if len(files) == 0 {
		return ""
	}
	return files[0].Name.Name
}

// runInference is the first phase of -infer: it analyses the program,
// writes the additions to a file, and runs the helper again on the
// program with them (CBMC_GO_INFERRED), exiting as it exits.
func runInference(ld *loader, mainFiles []*ast.File, info *types.Info) {
	drop := map[string]bool{}
	if name := os.Getenv("CBMC_GO_INFER_DROP"); name != "" {
		if data, err := os.ReadFile(name); err == nil {
			for _, line := range strings.Split(string(data), "\n") {
				if line = strings.TrimSpace(line); line != "" {
					drop[line] = true
				}
			}
		}
	}
	inf, warnings := inferAnnotations(ld.fset, info, userFiles(ld, mainFiles), drop)
	for _, w := range warnings {
		fmt.Fprintln(os.Stderr, "cbmc-go-helper -infer:", w)
	}
	for _, g := range inf.Generated {
		if err := os.WriteFile(g.Name, []byte(g.Source), 0o644); err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(2)
		}
	}
	data, err := json.Marshal(inf)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}
	tmp, err := os.CreateTemp("", "cbmc-inferred-*.json")
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}
	tmp.Write(data)
	tmp.Close()
	defer os.Remove(tmp.Name())
	var args []string
	for _, a := range os.Args[1:] {
		if a != "-infer" && a != "--infer" {
			args = append(args, a)
		}
	}
	cmd := exec.Command(os.Args[0], args...)
	cmd.Env = append(os.Environ(), "CBMC_GO_INFERRED="+tmp.Name())
	cmd.Stdin, cmd.Stdout, cmd.Stderr = os.Stdin, os.Stdout, os.Stderr
	err = cmd.Run()
	for _, g := range inf.Generated {
		if os.Getenv("CBMC_GO_INFER_KEEP") == "" {
			os.RemoveAll(filepath.Dir(g.Name))
		}
	}
	if exit, ok := err.(*exec.ExitError); ok {
		os.Exit(exit.ExitCode())
	} else if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}
	os.Exit(0)
}

// loadInferred reads the additions of the first phase (CBMC_GO_INFERRED),
// or returns nil.
func loadInferred() *inferred {
	name := os.Getenv("CBMC_GO_INFERRED")
	if name == "" {
		return nil
	}
	data, err := os.ReadFile(name)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}
	inf := &inferred{}
	if err := json.Unmarshal(data, inf); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}
	return inf
}

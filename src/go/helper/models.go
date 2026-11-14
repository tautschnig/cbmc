// Models of standard-library packages.

package main

import (
	"embed"
	"go/ast"
	"go/build"
	"go/constant"
	"go/parser"
	"go/token"
	"go/types"
	"io/fs"
	pathpkg "path"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"unicode/utf8"
)

// Models of standard-library functions (Go1.27 does not specify the
// library; the front-end cannot convert its real implementation, which
// uses unsafe and assembly). models/<path>/*.go is the package
// "cprover/std/<path>"; a call of function F of package <path> denotes the
// model's F if it exists with an identical signature. The real package
// (from the toolchain's export data) still provides the declarations, so
// that programs type-check exactly as with gc; calls of functions without a
// model are reported by the front-end.
//
//go:embed models
var modelFS embed.FS

const modelPrefix = "cprover/std/"

// Standard-library packages that their models replace: the program is
// type-checked against models/<path> as package <path>, so that only the
// API the model declares is available. Their types have methods that
// operate on state the real types keep in internal fields, which models of
// functions alone (see model) cannot reach.
var replaced = map[string]bool{"sync": true, "sync/atomic": true,
	"reflect": true, "os": true, "syscall": true, "internal/godebug": true,
	"unique": true, "runtime": true, "net": true, "net/http": true,
	"os/exec": true}

// Replaced packages that the program is type-checked against the real
// package of (from export data) nevertheless: their types occur in the
// signatures of other standard-library packages (reflect.Value in
// encoding/gob, ...), which must be the same types. The encoding then maps
// the real package's functions, methods and types to the model's of the
// same names (see model, modelMethod and replacementType), if their types
// are identical; the others have no model. Unlike a model of functions
// alone, such a model declares types of its own layout (os.File).
var checkedAgainstReal = map[string]bool{"reflect": true, "os": true,
	"syscall": true, "internal/godebug": true, "unique": true,
	"runtime": true, "net": true, "net/http": true,
	"os/exec": true}

// loadReplacement loads the model that replaces standard-library package
// path (see replaced).
func (l *loader) loadReplacement(path string) (*types.Package, error) {
	if sp, ok := l.byPath[path]; ok {
		return sp.pkg, nil
	}
	files, err := l.parseModel(path)
	if err != nil {
		return nil, err
	}
	return l.check(path, files).pkg, nil
}

// loadModel loads the model of standard-library package path, if any.
func (l *loader) loadModel(path string) error {
	if _, done := l.models[path]; done {
		return nil
	}
	l.models[path] = nil
	files, err := l.parseModel(path)
	if err != nil || files == nil {
		return err
	}
	l.models[path] = l.check(modelPrefix+path, files).pkg
	return nil
}

// Standard-library packages whose model is their own source in GOROOT:
// plain Go, without assembly, linkname'd variables or state that the
// front-end cannot model. Each maps to the files to use (all that go build
// selects for the target if nil) and the build tags to select them with.
// The source is type-checked as package "cprover/std/<path>", like other
// models, so that the real package's types (from export data) are not
// affected.
//
// With overrides, the functions, methods and package-level variables of
// models/<path> replace those of the same names (and receiver base types)
// in the source (and imports that no longer have uses are dropped).
var sourceModels = map[string]struct {
	files     []string
	tags      []string
	goarch    string // the architecture to select the files for, if not the target
	overrides bool
}{
	"cmp":                {},
	"internal/byteorder": {},
	// The bootstrap variant of the overflow and divide errors, rather than
	// the runtime's, which bits_errors.go links to.
	"math/bits": {tags: []string{"compiler_bootstrap"}},
	// The portable implementations (as for architectures without assembly):
	// MaxLen stays 0, so that callers never use Index and IndexString. The
	// runtime implements MakeNoZero.
	"internal/bytealg": {files: []string{"bytealg.go", "compare_generic.go",
		"count_generic.go", "equal_generic.go", "index_generic.go",
		"indexbyte_generic.go", "lastindexbyte_generic.go"},
		overrides: true},
	// overlaps compares addresses through package unsafe.
	"slices": {overrides: true},
	// The conversions between floating-point numbers and their bits use
	// package unsafe.
	"internal/strconv": {overrides: true},
	// Clone converts with unsafe.String.
	"internal/stringslite": {overrides: true},
	// The searches of models/strings are simpler loops.
	"strings": {overrides: true},
	"bytes":   {},
	// Decoding and encoding use the runtime's (cprover/rt).
	"unicode/utf8": {overrides: true},
	"unicode":      {overrides: true},
	"io":           {},
	// The pure Go arithmetic (as without assembly).
	"math/big": {tags: []string{"math_big_pure_go"}},
	// The files of an architecture without assembly for package math (the
	// functions are portable Go there), and the bit conversions and
	// rounding of models/math.
	"math": {goarch: "mips64", overrides: true},
	// The runtime's clock and timers, and the local time zone (see
	// models/time).
	"time": {overrides: true},
	// Read, Write and Size use reflection, and are reported when called.
	"encoding/binary": {files: []string{"binary.go",
		"native_endian_little.go", "varint.go"}},
	// The integer formatting of the model is simpler than
	// internal/strconv's, which uses tables.
	"strconv": {overrides: true},
	// Packages whose functions only mention types of other packages (the
	// model's own types are not identical to the real package's).
	"encoding/hex": {},
	// Slice, SliceStable and SliceIsSorted use reflectlite there.
	"sort":          {overrides: true},
	"hash/fnv":      {},
	"unicode/utf16": {},
	// NewEncoding without loops (the package's initialisation calls it).
	"encoding/base64": {overrides: true},
	// The implementation of go1 (without GOEXPERIMENT=jsonv2), on the
	// model of reflect.
	"encoding/json": {files: []string{"decode.go", "encode.go", "fold.go",
		"indent.go", "scanner.go", "stream.go", "tables.go", "tags.go"}},
	"bufio": {},
	"path":  {},
	// The generator of rng.go (models/math/rand: arbitrary values), and
	// the GODEBUG settings at their defaults (without internal/godebug).
	"math/rand": {files: []string{"exp.go", "normal.go", "rand.go",
		"zipf.go"}, overrides: true},
	// The table of metacharacters is a constant (the package's
	// initialisation computes it otherwise).
	"regexp": {overrides: true},
	// The Unicode tables of package unicode are not modelled: parsing
	// \p{...} classes is reported where it is reached.
	"regexp/syntax": {},
	// The functions that use the file system (Glob, Walk, WalkDir, Abs,
	// EvalSymlinks) call package os, which has no model, and are reported
	// where they are reached.
	"path/filepath":         {overrides: true},
	"internal/filepathlite": {},
	"io/fs":                 {},
	"internal/oserror":      {},
	// The standard logger writes to a model of os.Stderr (models/log).
	"log":          {overrides: true},
	"log/internal": {},
	// flag: the command line of the program, which is arbitrary (see
	// package os's model).
	"flag":      {overrides: true},
	"context":   {overrides: true},
	"net/netip": {},
	"net/url":   {},
	// Plain Go.
	"container/heap":           {},
	"container/list":           {},
	"container/ring":           {},
	"encoding/base32":          {overrides: true},
	"encoding/csv":             {},
	"go/token":                 {overrides: true},
	"hash/adler32":             {},
	"io/ioutil":                {},
	"text/tabwriter":           {},
	"crypto":                   {},
	"image":                    {},
	"image/color":              {},
	"log/slog/internal/buffer": {},
	"log/slog":                 {},
	"log/slog/internal":        {},
	"internal/goexperiment":    {},
	"net/http/internal/ascii":  {},
	"net/textproto":            {overrides: true},
	// Media types only (TypeByExtension reads the system's tables).
	"mime": {files: []string{"grammar.go", "mediatype.go",
		"encodedword.go"}},
	// The portable implementation (without assembly); see models/hash/crc32.
	"hash/crc32": {goarch: "mips64", overrides: true},
	// Executing templates works, but symbolic execution of the parser
	// and of reflection makes even small templates slow (16 s for
	// "hi {{.}}!"; minutes for a few actions).
	"text/template":       {},
	"text/template/parse": {},
	"internal/fmtsort":    {},
	"maps":                {},
}

// parseSourceModel parses the files of the source model of path (see
// sourceModels).
func (l *loader) parseSourceModel(path string) ([]*ast.File, error) {
	sm := sourceModels[path]
	ctxt := build.Default
	if sm.goarch != "" {
		ctxt.GOARCH = sm.goarch
	}
	ctxt.BuildTags = append(append([]string(nil), ctxt.BuildTags...),
		sm.tags...)
	bp, err := ctxt.Import(path, "", 0)
	if err != nil {
		return nil, err
	}
	names := sm.files
	if names == nil {
		names = bp.GoFiles
	}
	var overrides []*ast.File
	replaced := map[string]bool{}
	if sm.overrides {
		if overrides, err = l.parseEmbeddedModel(path); err != nil {
			return nil, err
		}
		for _, f := range overrides {
			for _, d := range f.Decls {
				switch d := d.(type) {
				case *ast.FuncDecl:
					replaced[funcKey(d)] = true
				case *ast.GenDecl:
					if d.Tok == token.VAR {
						for _, spec := range d.Specs {
							for _, name := range spec.(*ast.ValueSpec).Names {
								replaced[name.Name] = true
							}
						}
					}
				}
			}
		}
	}
	var files []*ast.File
	for _, name := range names {
		abs := filepath.Join(bp.Dir, name)
		f, err := parser.ParseFile(l.fset, abs, nil, parser.SkipObjectResolution)
		if err != nil {
			return nil, err
		}
		if len(replaced) > 0 {
			override(f, replaced)
		}
		l.addFile(abs, f)
		files = append(files, f)
	}
	return append(files, overrides...), nil
}

// funcKey names a function or method declaration for override: F, or T.M
// for a method M with receiver base type T.
func funcKey(d *ast.FuncDecl) string {
	if d.Recv == nil || len(d.Recv.List) == 0 {
		return d.Name.Name
	}
	t := d.Recv.List[0].Type
	if star, ok := t.(*ast.StarExpr); ok {
		t = star.X
	}
	switch x := t.(type) {
	case *ast.IndexExpr:
		t = x.X
	case *ast.IndexListExpr:
		t = x.X
	}
	if id, ok := t.(*ast.Ident); ok {
		return id.Name + "." + d.Name.Name
	}
	return d.Name.Name
}

// override removes the functions, methods and package-level variables
// named in replaced (see funcKey) from f, and the imports that then have
// no uses.
func override(f *ast.File, replaced map[string]bool) {
	var decls []ast.Decl
	for _, d := range f.Decls {
		if fd, ok := d.(*ast.FuncDecl); ok && replaced[funcKey(fd)] {
			continue
		}
		if gd, ok := d.(*ast.GenDecl); ok && gd.Tok == token.VAR {
			// Variables declared together are replaced together.
			var specs []ast.Spec
			for _, spec := range gd.Specs {
				if vs := spec.(*ast.ValueSpec); !replaced[vs.Names[0].Name] {
					specs = append(specs, spec)
				}
			}
			if len(specs) == 0 {
				continue
			}
			gd.Specs = specs
		}
		decls = append(decls, d)
	}
	f.Decls = decls
	used := map[string]bool{}
	ast.Inspect(f, func(n ast.Node) bool {
		if sel, ok := n.(*ast.SelectorExpr); ok {
			if id, ok := sel.X.(*ast.Ident); ok {
				used[id.Name] = true
			}
		}
		return true
	})
	decls = nil
	for _, d := range f.Decls {
		gd, ok := d.(*ast.GenDecl)
		if !ok || gd.Tok != token.IMPORT {
			decls = append(decls, d)
			continue
		}
		var specs []ast.Spec
		for _, spec := range gd.Specs {
			is := spec.(*ast.ImportSpec)
			name := pathpkg.Base(strings.Trim(is.Path.Value, `"`))
			if is.Name != nil {
				name = is.Name.Name
			}
			if name == "_" || name == "." || used[name] {
				specs = append(specs, spec)
			}
		}
		// A declaration without imports left is dropped (go/ast cannot
		// give the end of an empty one without parentheses).
		if len(specs) > 0 {
			gd.Specs = specs
			decls = append(decls, gd)
		}
	}
	f.Decls = decls
}

// parseModel parses the files of models/<path>, or of the source model of
// path (see sourceModels); none if there is no model.
func (l *loader) parseModel(path string) ([]*ast.File, error) {
	if _, ok := sourceModels[path]; ok {
		return l.parseSourceModel(path)
	}
	return l.parseEmbeddedModel(path)
}

// parseEmbeddedModel parses the files of models/<path>; none if there are
// none.
func (l *loader) parseEmbeddedModel(path string) ([]*ast.File, error) {
	dir := "models/" + path
	entries, err := fs.ReadDir(modelFS, dir)
	if err != nil {
		return nil, nil // no model
	}
	var files []*ast.File
	for _, e := range entries {
		if !strings.HasSuffix(e.Name(), ".go") {
			continue
		}
		src, err := fs.ReadFile(modelFS, dir+"/"+e.Name())
		if err != nil {
			return nil, err
		}
		name := modelPrefix + path + "/" + e.Name()
		f, err := parser.ParseFile(l.fset, name, src, parser.SkipObjectResolution)
		if err != nil {
			return nil, err
		}
		l.addFile(name, f)
		files = append(files, f)
	}
	return files, nil
}

// model returns the model of standard-library function f, or nil.
func (l *loader) model(f *types.Func) *types.Func {
	if f.Pkg() == nil || isMethod(f) {
		return nil
	}
	if r := l.replacementFunc(f); r != nil {
		return r
	}
	m := l.models[f.Pkg().Path()]
	if m == nil {
		return nil
	}
	mf, _ := m.Scope().Lookup(f.Name()).(*types.Func)
	// The signature of a source model's function mentions the model's own
	// types, which stand for the real ones (see realType), and reflect's
	// model's, which the real ones stand for (see identical).
	if mf == nil || !l.enc.identical(l.enc.realSignature(mf.Type()), f.Type()) {
		return nil
	}
	return mf
}

// replacementFunc returns the function of the model of a package in
// checkedAgainstReal that function f of the real package stands for (the
// function of the same name), or nil.
func (l *loader) replacementFunc(f *types.Func) *types.Func {
	path := f.Pkg().Path()
	if !checkedAgainstReal[path] {
		return nil
	}
	sp := l.byPath[path]
	if sp == nil || sp.pkg == f.Pkg() {
		return nil
	}
	mf, _ := sp.pkg.Scope().Lookup(f.Name()).(*types.Func)
	// Generic functions are compared by their instances (see genericModel).
	if mf == nil || f.Signature().TypeParams().Len() == 0 &&
		!l.enc.identical(mf.Type(), f.Type()) {
		return nil
	}
	return mf
}

// realType returns the named type of the real standard-library package
// that a named type of its source model (see sourceModels) stands for, or
// t. The model's values then have the real types, as gc's do, so that type
// assertions and switches of the program (whose types are the real ones)
// see them; the methods of the real types are the model's (see
// modelMethod). The two types have the same declaration, from the same
// source.
func (e *encoder) realType(t types.Type) types.Type {
	if e.loader == nil {
		return t
	}
	// Aliases (os.PathError for io/fs.PathError) stand for their types.
	t = types.Unalias(t)
	// Types composed of model types are composed of the real ones, so that
	// they are identical to the program's.
	switch x := t.(type) {
	case *types.Pointer:
		if el := e.realType(x.Elem()); el != x.Elem() {
			return types.NewPointer(el)
		}
		return t
	case *types.Slice:
		if el := e.realType(x.Elem()); el != x.Elem() {
			return types.NewSlice(el)
		}
		return t
	case *types.Array:
		if el := e.realType(x.Elem()); el != x.Elem() {
			return types.NewArray(el, x.Len())
		}
		return t
	case *types.Map:
		k, v := e.realType(x.Key()), e.realType(x.Elem())
		if k != x.Key() || v != x.Elem() {
			return types.NewMap(k, v)
		}
		return t
	case *types.Chan:
		if el := e.realType(x.Elem()); el != x.Elem() {
			return types.NewChan(x.Dir(), el)
		}
		return t
	}
	n, ok := t.(*types.Named)
	if !ok || n.Obj().Pkg() == nil {
		return t
	}
	if r := e.replacementType(n); r != nil {
		return r
	}
	if n.TypeParams().Len() > 0 {
		return t
	}
	path, ok := strings.CutPrefix(n.Obj().Pkg().Path(), modelPrefix)
	if !ok {
		return t
	}
	if _, isSource := sourceModels[path]; !isSource {
		return t
	}
	real := e.loader.real[path]
	if real == nil {
		return t
	}
	tn, _ := real.Scope().Lookup(n.Obj().Name()).(*types.TypeName)
	if tn == nil || tn.IsAlias() {
		return t
	}
	return tn.Type()
}

// replacementType returns the type of the model of a replaced package (see
// replaced) that named type n of the real package stands for, or nil. The
// real package is that of the standard-library packages loaded from
// export data, whose types (e.g., the fields of a struct) may refer to its
// types; those must be the model's, which has the same path and so the
// same object ids. A type that the model does not declare stays the real
// one.
func (e *encoder) replacementType(n *types.Named) types.Type {
	path := n.Obj().Pkg().Path()
	if !replaced[path] {
		return nil
	}
	sp := e.loader.byPath[path]
	if sp == nil || sp.pkg == n.Obj().Pkg() {
		return nil
	}
	tn, _ := sp.pkg.Scope().Lookup(n.Obj().Name()).(*types.TypeName)
	if tn == nil {
		return nil
	}
	args := n.TypeArgs()
	if args.Len() == 0 {
		return tn.Type()
	}
	var targs []types.Type
	for i := 0; i < args.Len(); i++ {
		targs = append(targs, e.realType(args.At(i)))
	}
	inst, err := types.Instantiate(e.ctxt, tn.Type(), targs, false)
	if err != nil {
		return nil
	}
	return inst
}

// realTuple maps the types of tup with realType, reporting whether any
// changed.
//
// Signatures are not mapped (their parameters are the objects that the
// function bodies refer to), except by realSignature.
func (e *encoder) realTuple(tup *types.Tuple) (*types.Tuple, bool) {
	changed := false
	var vars []*types.Var
	for i := 0; i < tup.Len(); i++ {
		v := tup.At(i)
		t := e.realType(v.Type())
		if t != v.Type() {
			changed = true
			v = types.NewParam(v.Pos(), v.Pkg(), v.Name(), t)
		}
		vars = append(vars, v)
	}
	if !changed {
		return tup, false
	}
	return types.NewTuple(vars...), true
}

// realSignature is realType for the signature of a function (see model):
// its parameters' types mapped.
func (e *encoder) realSignature(t types.Type) types.Type {
	x, ok := t.(*types.Signature)
	if !ok || x.TypeParams().Len() > 0 || x.Recv() != nil {
		return t
	}
	params, pc := e.realTuple(x.Params())
	results, rc := e.realTuple(x.Results())
	if !pc && !rc {
		return t
	}
	return types.NewSignatureType(nil, nil, nil, params, results, x.Variadic())
}

// modelMethod returns the method of the source model's type (see
// realType), or of the replacement's type (see replacementType), that
// method f of a real standard-library type stands for, or nil.
func (l *loader) modelMethod(f *types.Func) *types.Func {
	if !isMethod(f) || f.Pkg() == nil {
		return nil
	}
	path := f.Pkg().Path()
	model := l.models[path]
	if replaced[path] {
		if sp := l.byPath[path]; sp != nil && sp.pkg != f.Pkg() {
			model = sp.pkg
		} else {
			return nil
		}
	} else if _, isSource := sourceModels[path]; !isSource || model == nil {
		return nil
	}
	recv := f.Signature().Recv().Type()
	if p, ok := recv.(*types.Pointer); ok {
		recv = p.Elem()
	}
	n, ok := recv.(*types.Named)
	if !ok {
		return nil
	}
	tn, _ := model.Scope().Lookup(n.Obj().Name()).(*types.TypeName)
	if tn == nil {
		return nil
	}
	typ := tn.Type()
	if n.TypeParams().Len() > 0 {
		// A method of an instance of a generic type of a replaced package
		// is the method of the model's instance (see replacementType).
		if !replaced[path] || n.TypeArgs().Len() == 0 {
			return nil
		}
		if typ = l.enc.replacementType(n); typ == nil {
			return nil
		}
	}
	m, _, _ := types.LookupFieldOrMethod(typ, true, tn.Pkg(), f.Name())
	mf, _ := m.(*types.Func)
	if mf == nil || mf.Pkg() != tn.Pkg() {
		return nil
	}
	if replaced[path] && !l.enc.identical(mf.Signature(), f.Signature()) {
		return nil
	}
	return mf
}

// modelVar returns the model of package-level variable v of the standard
// library, a variable of the same name and an identical type in the
// package's model, or nil.
func (l *loader) modelVar(v *types.Var) *types.Var {
	if v.Pkg() == nil || v.Parent() != v.Pkg().Scope() {
		return nil
	}
	m := l.models[v.Pkg().Path()]
	if checkedAgainstReal[v.Pkg().Path()] {
		if sp := l.byPath[v.Pkg().Path()]; sp != nil && sp.pkg != v.Pkg() {
			m = sp.pkg
		}
	}
	if m == nil {
		return nil
	}
	mv, _ := m.Scope().Lookup(v.Name()).(*types.Var)
	// The type of a source model's variable mentions the model's own types,
	// which stand for the real ones (see realType), and that of a replaced
	// package's those that the real ones stand for (see identical).
	if mv == nil || !l.enc.identical(l.enc.realType(mv.Type()), v.Type()) {
		return nil
	}
	return mv
}

// genericModel returns the model of generic standard-library function f,
// if its instance is identical to inst.
func (e *encoder) genericModel(f *types.Func, inst types.Instance) *types.Func {
	if f == nil || e.loader == nil || isMethod(f) || f.Pkg() == nil {
		return nil
	}
	if r := e.loader.replacementFunc(f); r != nil && e.genericDecls[r] != nil {
		return r
	}
	m := e.loader.models[f.Pkg().Path()]
	if m == nil {
		return nil
	}
	mf, _ := m.Scope().Lookup(f.Name()).(*types.Func)
	if mf == nil || e.genericDecls[mf] == nil {
		return nil
	}
	t, err := types.Instantiate(e.ctxt, mf.Type(), typeList(inst.TypeArgs),
		true)
	if err != nil || !types.Identical(t, inst.Type) {
		return nil
	}
	return mf
}

// errorfWraps returns, for a call of fmt.Errorf with the constant format
// and nargs operands, the operands that its %w verbs wrap, as fmt's
// doPrintf collects them (p.wrappedErrs, in the order of the verbs, with
// repetitions), and whether the format has explicit argument indexes
// (p.reordered). Only the operand numbering of doPrintf is followed: the
// flags, widths, precisions and verbs, not the formatting.
func errorfWraps(format string, nargs int) (wrapped []int, reordered bool) {
	end := len(format)
	argNum := 0
	afterIndex := false
	goodArgNum := true
	// argNumber is pp.argNumber.
	argNumber := func(i int) (int, int, bool) {
		if len(format) <= i || format[i] != '[' {
			return argNum, i, false
		}
		reordered = true
		index, wid, ok := parseArgNumber(format[i:])
		if ok && 0 <= index && index < nargs {
			return index, i + wid, true
		}
		goodArgNum = false
		return argNum, i + wid, ok
	}
	// intFromArg advances over a '*' operand.
	intFromArg := func() {
		if argNum < nargs {
			argNum++
		}
	}
formatLoop:
	for i := 0; i < end; {
		goodArgNum = true
		for i < end && format[i] != '%' {
			i++
		}
		if i >= end {
			break
		}
		i++
	simpleFormat:
		for ; i < end; i++ {
			c := format[i]
			switch c {
			case '#', '0', '+', '-', ' ':
			default:
				if 'a' <= c && c <= 'z' && argNum < nargs {
					if c == 'w' {
						wrapped = append(wrapped, argNum)
					}
					argNum++
					i++
					continue formatLoop
				}
				break simpleFormat
			}
		}
		argNum, i, afterIndex = argNumber(i)
		if i < end && format[i] == '*' {
			i++
			intFromArg()
			afterIndex = false
		} else {
			var present bool
			_, present, i = parsenum(format, i, end)
			if afterIndex && present {
				goodArgNum = false
			}
		}
		if i+1 < end && format[i] == '.' {
			i++
			if afterIndex {
				goodArgNum = false
			}
			argNum, i, afterIndex = argNumber(i)
			if i < end && format[i] == '*' {
				i++
				intFromArg()
				afterIndex = false
			} else {
				_, _, i = parsenum(format, i, end)
			}
		}
		if !afterIndex {
			argNum, i, afterIndex = argNumber(i)
		}
		if i >= end {
			break
		}
		verb, size := utf8.DecodeRuneInString(format[i:])
		i += size
		switch {
		case verb == '%', !goodArgNum, argNum >= nargs:
		default:
			if verb == 'w' {
				wrapped = append(wrapped, argNum)
			}
			argNum++
		}
	}
	return wrapped, reordered
}

// parseArgNumber is fmt's: the index of "[n]" at the start of format.
func parseArgNumber(format string) (index int, wid int, ok bool) {
	if len(format) < 3 {
		return 0, 1, false
	}
	for i := 1; i < len(format); i++ {
		if format[i] == ']' {
			width, ok, newi := parsenum(format, 1, i)
			if !ok || newi != i {
				return 0, i + 1, false
			}
			return width - 1, i + 1, true
		}
	}
	return 0, 1, false
}

// parsenum is fmt's: the number at format[start:end].
func parsenum(s string, start, end int) (num int, isnum bool, newi int) {
	if start >= end {
		return 0, false, end
	}
	for newi = start; newi < end && '0' <= s[newi] && s[newi] <= '9'; newi++ {
		if num > 1e6 || num < -1e6 {
			return 0, false, end
		}
		num = num*10 + int(s[newi]-'0')
		isnum = true
	}
	return
}

// errorfCall rewrites a call of fmt.Errorf with a constant format, whose
// operands are not a spread slice, into a call of the model's errorfKnown
// with what the format determines (see errorfWraps): the number of %w
// verbs (as fmt counts them), the operands the error keeps (a bit mask, in
// the operands' order, which is fmt's), and whether no formatting is
// needed (then the text is the format). The model alone cannot read the
// format without a loop over its bytes.
func (e *encoder) errorfCall(c *ast.CallExpr, out map[string]any) {
	var id *ast.Ident
	switch f := ast.Unparen(c.Fun).(type) {
	case *ast.Ident:
		id = f
	case *ast.SelectorExpr:
		id = f.Sel
	}
	if id == nil || c.Ellipsis.IsValid() || len(c.Args) == 0 {
		return
	}
	f, ok := e.info.Uses[id].(*types.Func)
	if !ok || f.Pkg() == nil || f.Pkg().Path() != "fmt" || f.Name() != "Errorf" {
		return
	}
	m := e.loader.models["fmt"]
	if m == nil {
		return
	}
	known, _ := m.Scope().Lookup("errorfKnown").(*types.Func)
	tv, ok := e.info.Types[c.Args[0]]
	if known == nil || !ok || tv.Value == nil ||
		tv.Value.Kind() != constant.String {
		return
	}
	format := constant.StringVal(tv.Value)
	nargs := len(c.Args) - 1
	if nargs >= 64 {
		return
	}
	wrapped, reordered := errorfWraps(format, nargs)
	if reordered {
		slices.Sort(wrapped)
	}
	var mask uint64
	for _, argNum := range wrapped {
		mask |= 1 << argNum // repetitions are dropped, as fmt does
	}
	plain := nargs == 0 && !strings.Contains(format, "%")
	pos := out["_p"]
	constArg := func(t types.Type, value, kind string) map[string]any {
		return map[string]any{"_k": "BasicLit", "_p": pos, "_t": e.typ(t),
			"_cv": value, "_cvk": kind}
	}
	out["Fun"] = map[string]any{"_k": "Ident", "_p": pos, "Name": known.Name(),
		"_obj": e.objID(known), "_t": e.typ(known.Type())}
	args := []any{
		constArg(types.Typ[types.Int], strconv.Itoa(len(wrapped)), "int"),
		constArg(types.Typ[types.Uint64], strconv.FormatUint(mask, 10), "int"),
		constArg(types.Typ[types.Bool], strconv.FormatBool(plain), "bool"),
	}
	out["Args"] = append(args, out["Args"].([]any)...)
}

// inLibraryModel reports whether pos is in the source of a model of the
// standard library: an embedded model (models/<path>) or the GOROOT
// source of a source model (see sourceModels), but not the program.
func (e *encoder) inLibraryModel(pos token.Pos) bool {
	name := e.fset.Position(pos).Filename
	return strings.HasPrefix(name, modelPrefix) ||
		strings.HasPrefix(name, filepath.Join(build.Default.GOROOT, "src")+
			string(filepath.Separator))
}

// poolShortcut returns, for method Get or Put of the model of sync.Pool,
// the variant that ignores the pool (getFresh, putNothing), or nil. The
// models of the standard library call those instead (see node): sync.Pool
// may treat a pool as empty in Get and drop items at any time, and the
// objects that the library's own pools hold are internal to it, so this
// keeps one of gc's behaviours (the one where the pool is never used),
// while the nondeterministic reuse of objects would merge the states of
// their uses (e.g., of the machines of regexp, or json's encoders).
func (l *loader) poolShortcut(f *types.Func) *types.Func {
	if !isMethod(f) || f.Pkg() == nil || f.Pkg().Path() != "sync" {
		return nil
	}
	n := recvNamed(f)
	if n == nil || n.Obj().Name() != "Pool" {
		return nil
	}
	var name string
	switch f.Name() {
	case "Get":
		name = "getFresh"
	case "Put":
		name = "putNothing"
	default:
		return nil
	}
	m, _, _ := types.LookupFieldOrMethod(types.NewPointer(n), false,
		n.Obj().Pkg(), name)
	mf, _ := m.(*types.Func)
	return mf
}

// Pruning of the functions that the program cannot reach.

package main

import "strings"

// prune removes from the encoded files asts the declarations of functions
// (not methods) that the program cannot reach, so that the front-end does
// not load and convert them: most of the source models are functions that
// a program does not call (math's for a program that uses strconv).
//
// The roots are the functions and methods of the program's own package
// (main, and the entry function of --function; unsupported constructs in
// them are reported even where unreachable), the init functions, the
// initialisers of package variables (packages), and the runtime package
// cprover/rt (whose functions the front-end calls by name). Methods are
// reached by name through interfaces (see below), or all of them with
// keepMethods (when the program calls methods through reflect, which names
// none). A function is reachable if a reachable declaration or initialiser
// refers to its object id (in "_obj", "_impl" or a selection's "obj"),
// which covers calls, function values, and the helper's rewrites
// (instances, models, Errorf).
//
// The initialisers of the variables of other packages than the program's
// and the runtime's are roots only if their values may have effects (see
// effectFree) or if something reachable refers to the variables. The
// others are removed from packages: most are tables of the models (math's,
// regexp/syntax's), whose initialisation costs symbolic execution, and the
// variables keep their zero values, which nothing reads.
//
// Last, the values of package-level variable declarations (which the
// front-end reads from packages instead) and the objects that nothing
// left refers to are removed (see dropUnreferenced).
func prune(asts []any, packages []any, types []any, mainPkg string,
	objects map[string]any, keepMethods bool) {
	funcs := map[string]map[string]any{}
	methodsByName := map[string][]string{}
	var roots []string
	for _, a := range asts {
		file, _ := a.(map[string]any)
		decls, _ := file["Decls"].([]any)
		for _, d := range decls {
			decl, _ := d.(map[string]any)
			if decl["_k"] != "FuncDecl" {
				continue
			}
			name, _ := decl["Name"].(map[string]any)
			id, _ := name["_obj"].(string)
			if id == "" {
				continue
			}
			funcs[id] = decl
			if decl["Recv"] != nil {
				name, _ := name["Name"].(string)
				methodsByName[name] = append(methodsByName[name], id)
			}
			if (keepMethods && decl["Recv"] != nil) ||
				strings.HasPrefix(id, mainPkg+".") ||
				strings.Contains(id, ".init#") ||
				strings.HasPrefix(id, runtimePath+".") {
				roots = append(roots, id)
			}
		}
	}
	reached := map[string]bool{}
	var work []string
	refer := func(n any) {
		var walk func(n any)
		walk = func(n any) {
			switch x := n.(type) {
			case map[string]any:
				for _, k := range []string{"_obj", "_impl"} {
					if id, ok := x[k].(string); ok && !reached[id] {
						work = append(work, id)
					}
				}
				if sel, ok := x["_sel"].(map[string]any); ok {
					if id, ok := sel["obj"].(string); ok && !reached[id] {
						work = append(work, id)
					}
				}
				for _, v := range x {
					walk(v)
				}
			case []any:
				for _, v := range x {
					walk(v)
				}
			}
		}
		walk(n)
	}
	// A method of an interface that the program refers to (calls, or takes
	// as a method value) may be called through any interface value whose
	// dynamic type has a method of that name: all methods of that name are
	// reachable. So are they for any other method without a declaration
	// here (e.g., of a type without a model). A reference to a declared
	// method is a static call (or value) of that method only.
	names := map[string]bool{}
	reach := func() {
		for len(work) > 0 {
			id := work[len(work)-1]
			work = work[:len(work)-1]
			if reached[id] {
				continue
			}
			reached[id] = true
			decl, declared := funcs[id]
			if declared {
				refer(decl)
			}
			if entry, ok := objects[id].(map[string]any); ok && !declared &&
				entry["kind"] == "func" && entry["method"] == true {
				name, _ := entry["name"].(string)
				if !names[name] {
					names[name] = true
					work = append(work, methodsByName[name]...)
				}
			}
		}
	}

	// The initialisers: those that are roots now, the others once
	// something reachable refers to one of their variables.
	type initialiser struct {
		init map[string]any
		lhs  []string
	}
	var pending []initialiser
	work = append(work, roots...)
	for _, p := range packages {
		pkg, _ := p.(map[string]any)
		path, _ := pkg["path"].(string)
		inits, _ := pkg["init_order"].([]any)
		for _, i := range inits {
			init, _ := i.(map[string]any)
			if path == mainPkg || path == runtimePath ||
				!effectFree(init["rhs"], objects, types) {
				refer(init)
				continue
			}
			lhs, _ := init["lhs"].([]string)
			pending = append(pending, initialiser{init, lhs})
		}
	}
	for {
		reach()
		var rest []initialiser
		for _, i := range pending {
			used := false
			for _, l := range i.lhs {
				used = used || reached[l]
			}
			if used {
				refer(i.init)
			} else {
				rest = append(rest, i)
			}
		}
		if len(rest) == len(pending) {
			break
		}
		pending = rest
	}
	// The initialisers left, by their first variable.
	unused := map[string]bool{}
	for _, i := range pending {
		unused[i.lhs[0]] = true
	}
	// The variables that kept initialisers assign.
	assigned := map[string]bool{}
	for _, p := range packages {
		pkg, _ := p.(map[string]any)
		inits, _ := pkg["init_order"].([]any)
		for _, i := range inits {
			init, _ := i.(map[string]any)
			lhs, _ := init["lhs"].([]string)
			if len(lhs) > 0 && unused[lhs[0]] {
				continue
			}
			for _, l := range lhs {
				assigned[l] = true
			}
		}
	}
	for _, p := range packages {
		pkg, _ := p.(map[string]any)
		inits, _ := pkg["init_order"].([]any)
		kept := []any{}
		for _, i := range inits {
			init, _ := i.(map[string]any)
			lhs, _ := init["lhs"].([]string)
			if len(lhs) > 0 && unused[lhs[0]] {
				continue
			}
			kept = append(kept, i)
		}
		pkg["init_order"] = kept
	}

	for _, a := range asts {
		file, _ := a.(map[string]any)
		decls, ok := file["Decls"].([]any)
		if !ok {
			continue
		}
		kept := decls[:0]
		for _, d := range decls {
			decl, _ := d.(map[string]any)
			if decl["_k"] == "FuncDecl" {
				name, _ := decl["Name"].(map[string]any)
				if id, _ := name["_obj"].(string); id != "" && !reached[id] {
					continue
				}
			}
			if decl["_k"] == "GenDecl" && decl["Tok"] == "var" &&
				!dropUnusedVars(decl, reached, assigned, mainPkg) {
				continue
			}
			kept = append(kept, d)
		}
		file["Decls"] = kept
	}
	dropUnreferenced(asts, packages, types, objects)
}

// dropUnusedVars removes from the package-level variable declaration decl
// the specifications whose variables nothing reachable refers to and no
// kept initialiser assigns (their initialisers have been removed, see
// prune), in packages other than the program's and the runtime's: they
// would only be zero-initialised (unicode's hundreds of tables). It
// reports whether any specification is left.
func dropUnusedVars(decl map[string]any, reached, assigned map[string]bool,
	mainPkg string) bool {
	specs, _ := decl["Specs"].([]any)
	kept := []any{}
	for _, s := range specs {
		spec, _ := s.(map[string]any)
		names, _ := spec["Names"].([]any)
		used := len(names) == 0
		for _, n := range names {
			name, _ := n.(map[string]any)
			id, _ := name["_obj"].(string)
			if id == "" || reached[id] || assigned[id] ||
				strings.HasPrefix(id, mainPkg+".") ||
				strings.HasPrefix(id, runtimePath+".") {
				used = true
			}
		}
		if used {
			kept = append(kept, s)
		}
	}
	decl["Specs"] = kept
	return len(kept) > 0
}

// dropUnreferenced removes the values of the package-level variable
// declarations of asts, and the objects that neither asts, packages nor
// types refer to (in "_obj", "_impl" or "obj"), except those of the
// runtime package, which the front-end also looks up by name.
func dropUnreferenced(asts []any, packages []any, types []any,
	objects map[string]any) {
	for _, a := range asts {
		file, _ := a.(map[string]any)
		decls, _ := file["Decls"].([]any)
		for _, d := range decls {
			decl, _ := d.(map[string]any)
			if decl["_k"] != "GenDecl" || decl["Tok"] != "var" {
				continue
			}
			specs, _ := decl["Specs"].([]any)
			for _, s := range specs {
				if spec, ok := s.(map[string]any); ok {
					delete(spec, "Values")
				}
			}
		}
	}
	used := map[string]bool{}
	var walk func(n any)
	walk = func(n any) {
		switch x := n.(type) {
		case map[string]any:
			for _, k := range []string{"_obj", "_impl", "obj"} {
				if id, ok := x[k].(string); ok {
					used[id] = true
				}
			}
			for _, v := range x {
				walk(v)
			}
		case []any:
			for _, v := range x {
				walk(v)
			}
		}
	}
	walk(asts)
	walk(packages)
	walk(types)
	for id := range objects {
		if !used[id] && !strings.HasPrefix(id, runtimePath+".") {
			delete(objects, id)
		}
	}
}

// effectFree reports whether evaluating the encoded expression n has no
// effects, not even a panic: constants, composite literals of such
// (allocated with &), references to variables, functions and types,
// qualified identifiers, function literals (which are not called),
// conversions other than to arrays (which panic if the length of a slice
// differs), and calls of errors.New (whose model allocates the error).
func effectFree(n any, objects map[string]any, types []any) bool {
	x, ok := n.(map[string]any)
	if !ok {
		return n == nil
	}
	if _, constant := x["_cv"]; constant || x["_tx"] == true {
		return true
	}
	all := func(field string) bool {
		list, _ := x[field].([]any)
		for _, e := range list {
			if !effectFree(e, objects, types) {
				return false
			}
		}
		return true
	}
	switch x["_k"] {
	case "Ident", "FuncLit", "BasicLit":
		return true
	case "ParenExpr":
		return effectFree(x["X"], objects, types)
	case "KeyValueExpr":
		return effectFree(x["Key"], objects, types) &&
			effectFree(x["Value"], objects, types)
	case "CompositeLit":
		// Constant tables are encoded as values (_cvals, constantArray).
		return all("Elts")
	case "UnaryExpr":
		lit, _ := x["X"].(map[string]any)
		return x["Op"] == "&" && lit != nil && lit["_k"] == "CompositeLit" &&
			effectFree(lit, objects, types)
	case "CallExpr":
		args, _ := x["Args"].([]any)
		fun, _ := x["Fun"].(map[string]any)
		if fun == nil || len(args) != 1 || x["Ellipsis"] != nil ||
			!effectFree(args[0], objects, types) {
			return false
		}
		if fun["_tx"] == true {
			return !arrayType(x["_t"], types, true)
		}
		if sel, ok := fun["Sel"].(map[string]any); ok {
			return sel["_obj"] == "cprover/std/errors.New"
		}
		return false
	case "SelectorExpr":
		// A qualified identifier (a selection of a field may dereference
		// nil).
		pkg, _ := x["X"].(map[string]any)
		if pkg == nil || pkg["_k"] != "Ident" {
			return false
		}
		id, _ := pkg["_obj"].(string)
		entry, _ := objects[id].(map[string]any)
		return entry != nil && entry["kind"] == "package"
	}
	return false
}

// arrayType reports whether the type with index t (of an encoded node's
// "_t") is an array type, or, with pointer, a pointer to one, or not known.
func arrayType(t any, types []any, pointer bool) bool {
	index, ok := t.(int)
	if f, isFloat := t.(float64); isFloat {
		index, ok = int(f), true
	}
	if !ok || index < 0 || index >= len(types) {
		return true
	}
	entry, _ := types[index].(map[string]any)
	switch entry["k"] {
	case "named":
		return arrayType(entry["under"], types, pointer)
	case "array":
		return true
	case "pointer":
		return pointer && arrayType(entry["elem"], types, false)
	case nil:
		return true
	}
	return false
}

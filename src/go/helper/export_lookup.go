// Export data of the standard library for the gc importer, found with
// `go list -export -deps`, rather than the importer's own `go list -export`
// per package: each run of the go command costs about 45 ms, and the
// regexp model alone needs about 20 packages. The first run lists the
// package asked for and the modelled packages (see modelledPackages),
// whose models import further packages, with their dependencies (about 90
// packages, in about 60 ms); later runs, those that this did not cover.

package main

import (
	"bytes"
	"fmt"
	"go/build"
	"io"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
)

// exportLookup maps import paths of the standard library to their export
// data files, filled by list.
type exportLookup struct {
	files  map[string]string
	listed bool // whether the first run, with the modelled packages, was
}

// lookup opens the export data of path (see importer.Lookup).
func (e *exportLookup) lookup(path string) (io.ReadCloser, error) {
	file, ok := e.files[path]
	if !ok {
		paths := []string{path}
		if !e.listed {
			e.listed = true
			paths = append(paths, modelledPackages()...)
		}
		// A modelled package that does not exist for the target makes go
		// list fail; then only path.
		if err := e.list(paths...); err != nil {
			if len(paths) == 1 {
				return nil, err
			}
			if err := e.list(path); err != nil {
				return nil, err
			}
		}
		file = e.files[path]
	}
	if file == "" {
		return nil, fmt.Errorf("no export data for %q", path)
	}
	return os.Open(file)
}

// list records the export data files of paths and of their dependencies,
// as the gc importer's own lookup runs the go command: in GOROOT, so that
// no module applies.
func (e *exportLookup) list(paths ...string) error {
	goroot := build.Default.GOROOT
	args := []string{"list", "-export", "-deps", "-f",
		"{{.ImportPath}}\t{{.Export}}"}
	cmd := exec.Command(filepath.Join(goroot, "bin", "go"),
		append(args, paths...)...)
	cmd.Dir = goroot
	cmd.Env = append(os.Environ(), "PWD="+goroot, "GOROOT="+goroot)
	var stderr bytes.Buffer
	cmd.Stderr = &stderr
	out, err := cmd.Output()
	if err != nil {
		if stderr.Len() > 0 {
			return fmt.Errorf("%s", strings.TrimSpace(stderr.String()))
		}
		return err
	}
	for _, line := range strings.Split(strings.TrimSpace(string(out)), "\n") {
		if p, file, ok := strings.Cut(line, "\t"); ok {
			e.files[p] = file
		}
	}
	for _, path := range paths {
		if _, ok := e.files[path]; !ok {
			e.files[path] = "" // not reported: no export data
		}
	}
	return nil
}

// modelledPackages is the standard-library packages with models: their
// source (sourceModels) or a directory of models (modelFS).
func modelledPackages() []string {
	seen := map[string]bool{}
	var paths []string
	add := func(path string) {
		if !seen[path] {
			seen[path] = true
			paths = append(paths, path)
		}
	}
	for path := range sourceModels {
		add(path)
	}
	fs.WalkDir(modelFS, "models", func(name string, d fs.DirEntry,
		err error) error {
		if err == nil && !d.IsDir() && strings.HasSuffix(name, ".go") {
			add(strings.TrimPrefix(filepath.Dir(name), "models/"))
		}
		return nil
	})
	return paths
}

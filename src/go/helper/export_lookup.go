// Export data of the standard library for the gc importer, found with one
// `go list -export -deps` per package that the program imports directly
// (and that an earlier listing did not cover), rather than the importer's
// own `go list -export` per package: each run of the go command costs
// about 45 ms, and the regexp model alone needs about 20 packages.

package main

import (
	"bytes"
	"fmt"
	"go/build"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
)

// exportLookup maps import paths of the standard library to their export
// data files, filled by list.
type exportLookup struct {
	files map[string]string
}

// lookup opens the export data of path (see importer.Lookup).
func (e *exportLookup) lookup(path string) (io.ReadCloser, error) {
	file, ok := e.files[path]
	if !ok {
		if err := e.list(path); err != nil {
			return nil, err
		}
		file = e.files[path]
	}
	if file == "" {
		return nil, fmt.Errorf("no export data for %q", path)
	}
	return os.Open(file)
}

// list records the export data files of path and of its dependencies, as
// the gc importer's own lookup runs the go command: in GOROOT, so that no
// module applies.
func (e *exportLookup) list(path string) error {
	goroot := build.Default.GOROOT
	cmd := exec.Command(filepath.Join(goroot, "bin", "go"), "list", "-export",
		"-deps", "-f", "{{.ImportPath}}\t{{.Export}}", path)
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
	if _, ok := e.files[path]; !ok {
		e.files[path] = "" // not reported: no export data
	}
	return nil
}

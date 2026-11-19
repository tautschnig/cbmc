package main

import (
	"go/parser"
	"go/token"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strings"
	"testing"
)

// TestGobraCorpus measures, for the Go files under $GOBRA_CORPUS (such as
// Gobra's own tests), which files desugarGobra accepts, and why it rejects
// the others (spike B2.2 of doc/architectural/go-verification-roadmap.md).
func TestGobraCorpus(t *testing.T) {
	dir := os.Getenv("GOBRA_CORPUS")
	if dir == "" {
		t.Skip("GOBRA_CORPUS is not set")
	}
	var files, accepted, unparsed, specified int
	reasons := map[string]int{}
	position := regexp.MustCompile(`^[^ ]*:\d+:\d+: `)
	filepath.Walk(dir, func(path string, info os.FileInfo, err error) error {
		if err != nil || info.IsDir() || !strings.HasSuffix(path, ".go") {
			return nil
		}
		files++
		fset := token.NewFileSet()
		src, err := os.ReadFile(path)
		if err != nil {
			return nil
		}
		f, err := parser.ParseFile(fset, path, gobraUncomment(src), parser.ParseComments)
		if err != nil {
			unparsed++
			return nil
		}
		has := false
		for _, g := range f.Comments {
			has = has || isGobraComment(g)
		}
		if has {
			specified++
		}
		errs := desugarGobra(fset, f)
		if len(errs) == 0 {
			accepted++
		}
		seen := map[string]bool{}
		for _, e := range errs {
			r := position.ReplaceAllString(e.Error(), "")
			if !seen[r] {
				seen[r] = true
				reasons[r]++
			}
		}
		return nil
	})
	t.Logf("%d files (%d with //@, %d not parsed): %d accepted", files,
		specified, unparsed, accepted)
	var keys []string
	for r := range reasons {
		keys = append(keys, r)
	}
	sort.Slice(keys, func(i, j int) bool { return reasons[keys[i]] > reasons[keys[j]] })
	for _, r := range keys {
		t.Logf("%4d files: %s", reasons[r], r)
	}
}

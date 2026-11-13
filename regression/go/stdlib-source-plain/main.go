// Plain-Go standard-library packages from source: container/heap, list and
// ring, encoding/base32 and csv, go/token, hash/adler32, io/ioutil and
// text/tabwriter.
package main

import (
	"container/heap"
	"container/list"
	"container/ring"
	"cprover"
	"encoding/base32"
	"encoding/csv"
	"go/token"
	"hash/adler32"
	"io/ioutil"
	"os"
	"strings"
	"text/tabwriter"
)

type ints []int

func (h ints) Len() int           { return len(h) }
func (h ints) Less(i, j int) bool { return h[i] < h[j] }
func (h ints) Swap(i, j int)      { h[i], h[j] = h[j], h[i] }
func (h *ints) Push(x any)        { *h = append(*h, x.(int)) }
func (h *ints) Pop() any {
	old := *h
	n := len(old)
	x := old[n-1]
	*h = old[:n-1]
	return x
}

func main() {
	cprover.Assert(token.Lookup("range") == token.RANGE, "keyword")
	l := list.New()
	l.PushBack(1)
	l.PushFront(0)
	cprover.Assert(l.Len() == 2 && l.Front().Value == 0, "list")
	h := &ints{3, 1, 2}
	heap.Init(h)
	cprover.Assert(heap.Pop(h) == 1, "heap")
	r := ring.New(3)
	cprover.Assert(r.Len() == 3, "ring")
	cprover.Assert(base32.StdEncoding.EncodeToString([]byte("a")) == "ME======", "base32")
	rd := csv.NewReader(strings.NewReader("a,b\n"))
	rec, err := rd.Read()
	cprover.Assert(err == nil && len(rec) == 2 && rec[1] == "b", "csv")
	cprover.Assert(token.ADD.String() == "+", "token")
	cprover.Assert(token.IsExported("Foo"), "exported")
	cprover.Assert(adler32.Checksum([]byte("a")) == 0x00620062, "adler32")
	_, err = ioutil.ReadFile("x")
	_ = err
	w := tabwriter.NewWriter(os.Stdout, 0, 8, 1, ' ', 0)
	w.Flush()
	cprover.Assert(token.Lookup("x") != token.IDENT, "should fail")
}

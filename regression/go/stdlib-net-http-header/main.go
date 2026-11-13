// net/http's Header, StatusText and Error (the rest of net/http unmodelled).
package main

import (
	"cprover"
	"net/http"
	"strings"
)

type rec struct {
	h    http.Header
	code int
	body strings.Builder
}

func (r *rec) Header() http.Header         { return r.h }
func (r *rec) Write(b []byte) (int, error) { return r.body.Write(b) }
func (r *rec) WriteHeader(code int)        { r.code = code }

func main() {
	h := http.Header{}
	h.Set("content-type", "text/html")
	h.Add("X-A", "1")
	h.Add("x-a", "2")
	cprover.Assert(h.Get("Content-Type") == "text/html", "canonical")
	cprover.Assert(len(h.Values("X-A")) == 2, "values")
	h.Del("x-a")
	cprover.Assert(h.Get("X-A") == "", "deleted")
	cprover.Assert(http.StatusText(404) == "Not Found", "status")
	w := &rec{h: http.Header{}}
	http.Error(w, "bad", http.StatusBadRequest)
	cprover.Assert(w.code == 400 && w.h.Get("X-Content-Type-Options") == "nosniff", "error")
	cprover.Assert(w.body.String() == "bad", "should fail")
}

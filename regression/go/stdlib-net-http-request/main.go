// net/http's requests and handlers: a handler called with a request made
// by NewRequest, forms from the query and from a POST body, and
// registering handlers (serving is not modelled).
package main

import (
	"cprover"
	"net/http"
	"os"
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

func hello(w http.ResponseWriter, r *http.Request) {
	name := r.FormValue("name")
	if name == "" {
		http.Error(w, "missing name", http.StatusBadRequest)
		return
	}
	w.Write([]byte("hi " + name))
}

func main() {
	os.Setenv("GODEBUG", "") // the default settings

	req, err := http.NewRequest("GET", "http://x/hello?name=bob", nil)
	cprover.Assert(err == nil, "request")
	w := &rec{h: http.Header{}}
	hello(w, req)
	cprover.Assert(w.body.String() == "hi bob", "handler")

	empty, _ := http.NewRequest("GET", "http://x/hello", nil)
	w2 := &rec{h: http.Header{}}
	hello(w2, empty)
	cprover.Assert(w2.code == http.StatusBadRequest, "missing name")

	post, _ := http.NewRequest("POST", "http://x/hello", strings.NewReader("name=al"))
	post.Header.Set("Content-Type", "application/x-www-form-urlencoded")
	cprover.Assert(post.FormValue("name") == "al", "post form")

	http.HandleFunc("/hello", hello)
	defer func() {
		cprover.Assert(recover() != nil, "second registration panics")
	}()
	http.HandleFunc("/hello", hello)
	cprover.Assert(false, "not reached")
}

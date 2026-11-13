// Package net/url from source (with net/netip, unique and internal/godebug,
// whose settings are arbitrary).
package main

import (
	"cprover"
	"net/url"
)

func main() {
	u, err := url.Parse("https://user@example.com:8080/a/b?x=1#frag")
	cprover.Assert(err == nil, "parsed")
	cprover.Assert(u.Scheme == "https", "scheme")
	cprover.Assert(u.Host == "example.com:8080", "host")
	cprover.Assert(u.Port() == "8080", "port")
	cprover.Assert(u.Path == "/a/b", "path")
	cprover.Assert(u.Fragment == "frag", "fragment")
	cprover.Assert(u.User.Username() == "user", "user")
	cprover.Assert(u.String() == "https://user@example.com:8080/a/b?x=1#frag", "string")
	cprover.Assert(url.QueryEscape("a b") == "a+b", "escape")
	// GODEBUG=urlmaxqueryparams may limit the number of parameters.
	q, err := url.ParseQuery("x=1")
	cprover.Assert(err != nil || q.Get("x") == "1", "query")
	cprover.Assert(err == nil, "limit may be exceeded")
}

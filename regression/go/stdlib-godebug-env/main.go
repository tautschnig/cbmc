// GODEBUG is arbitrary until the program sets it; then settings take the
// values in it (as when os.Setenv changes GODEBUG in a real program):
// here, net/url's limit on the number of query parameters.
package main

import (
	"cprover"
	"net/url"
	"os"
)

func main() {
	_, err := url.ParseQuery("a=1&b=2")
	cprover.Assert(err == nil, "may exceed an arbitrary limit")

	os.Setenv("GODEBUG", "")
	_, err = url.ParseQuery("a=1&b=2")
	cprover.Assert(err == nil, "default limit")

	os.Setenv("GODEBUG", "urlmaxqueryparams=1")
	_, err = url.ParseQuery("a=1&b=2")
	cprover.Assert(err != nil, "limit of one parameter")
	_, err = url.ParseQuery("a=1")
	cprover.Assert(err == nil, "one parameter")
}

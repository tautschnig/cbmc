// A standard-library function without a model is reported, not ignored.
package main

import "mime"

func main() { _ = mime.TypeByExtension("x") }

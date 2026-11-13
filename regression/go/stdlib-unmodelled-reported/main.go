// A standard-library function without a model is reported, not ignored.
package main

import "net"

func main() { _ = net.JoinHostPort("x", "") }

package main

import "cprover"

var started = start() // starts a goroutine during package initialisation
var limit = 10        // initialised after start() runs

func start() bool {
	go reader()
	return true
}

func reader() {
	cprover.Assert(limit == 10, "initialised") // may run before limit = 10
}

func main() {
	var o int
	cprover.Own(&o)
	reader()
}

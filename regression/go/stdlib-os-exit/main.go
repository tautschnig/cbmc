// os.Exit ends the program: nothing after it runs, deferred functions
// included; what other goroutines did before is still checked.
package main

import (
	"cprover"
	"os"
	"sync"
)

func main() {
	var wg sync.WaitGroup
	wg.Add(1)
	go func() {
		cprover.Assert(len(os.Args) != 2, "goroutine before exit")
		wg.Done()
	}()
	wg.Wait()
	defer func() { cprover.Assert(false, "deferred") }()
	if len(os.Args) > 1 {
		os.Exit(2)
	}
	cprover.Assert(len(os.Args) == 1, "only without arguments")
	cprover.Assert(os.Args[0] != "prog", "program name arbitrary")
	os.Exit(0)
}

package main

import "cprover"

type msg struct{ p *int }

func producer(ch chan msg) {
	x := new(int)
	ch <- msg{x}
	*x = 1 // the sender keeps writing
}

func consumer(ch chan msg) {
	m := <-ch
	if m.p != nil {
		*m.p = 2 // race with the sender
	}
}

func main() {
	ch := make(chan msg, 1)
	var o int
	cprover.Own(&o)
	if cprover.Nondet[bool]() {
		producer(ch)
	} else {
		consumer(ch)
	}
}

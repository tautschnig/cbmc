package main

import "cprover"

type node struct {
	v    int
	next *node
}

func producer(ch chan *node) {
	tail := &node{}
	head := &node{next: tail}
	cprover.GiveTo(head, ch)
	ch <- head
	tail.v = 1 // the sender keeps the tail
}

func consumer(ch chan *node) {
	n := <-ch
	cprover.TakeFrom(n, ch)
	if n.next != nil {
		n.next.v = 2 // race with the sender on tail
	}
}

func main() {
	ch := make(chan *node, 1)
	cprover.ChanInvariant(ch, func(n *node) bool { return n != nil && cprover.OwnedBy(n, ch) })
	if cprover.Nondet[bool]() {
		producer(ch)
	} else {
		consumer(ch)
	}
}

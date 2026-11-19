package main

import (
	"bytes"
	"cprover"
)

type config struct{ key []byte }

func worker(c *config) {
	_ = bytes.Equal(c.key, []byte("k"))
}

func main() {
	c := &config{key: []byte("k")}
	cprover.Freeze(c)
	cprover.Freeze(&c.key[0])
	go worker(c)
}

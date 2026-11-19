package main

import (
	"cprover"
	"fmt"
	"strings"
)

type config struct {
	name  string
	limit int
}

func worker(c *config) {
	fmt.Println(c, c.limit)
	var b strings.Builder
	b.WriteString(c.name)
	_ = b.String()
}

func main() {
	c := &config{name: "x", limit: 3}
	cprover.Freeze(c)
	go worker(c)
}

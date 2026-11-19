package main

// @ pkgInvariant Inv()

var limit int = 0

// @ pred Inv() { acc(&limit) && limit > 0 }

type counter struct{ n int }

// @ pred (c *counter) Valid() { acc(c) && 0 <= c.n && c.n < 2 }

// @ requires c.Valid()
func (c *counter) inc() {
	// @ unfold c.Valid()
	c.n++
	// @ fold c.Valid()
}

// @ requires 0 <= n
// @ decreases 10 - n
func sum(n int) int {
	if n == 0 {
		return 0
	}
	return n + sum(n-1)
}

func main() {
	c := &counter{}
	c.inc()
	c.inc()
	_ = sum(2)
}

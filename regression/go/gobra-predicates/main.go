package main

// @ pkgInvariant Inv()

var limit int = 10

// @ pred Inv() { acc(&limit) && limit > 0 }

type counter struct{ n int }

/*@
pred (c *counter) Valid() {
	acc(c) && 0 <= c.n && c.n <= limit
}
@*/

func init() {
	// @ fold Inv()
}

// @ requires acc(c) && c.Valid() && Inv()
// @ ensures c.Valid()
func (c *counter) inc() {
	// @ unfold c.Valid()
	// @ defer fold c.Valid()
	if c.n < limit {
		c.n++
	}
}

// @ requires 0 <= n
// @ decreases n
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
	r := sum(3)
	// @ assert r == 6
}

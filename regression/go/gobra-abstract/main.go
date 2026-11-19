package main

// @ requires 0 <= n
// @ ensures res >= n
func next(n int) (res int)

func main() {
	r := next(3)
	// @ assert r >= 3
}

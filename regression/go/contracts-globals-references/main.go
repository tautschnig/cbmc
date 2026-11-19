package main

import "cprover"

type account struct{ balance int }

var current *account
var backup *account

// reset gives the current account a zero balance; the backup is another
// variable, which may refer to the same account
func reset() {
	cprover.Requires(current != nil && backup != nil)
	cprover.Assigns(current)
	cprover.Ensures(backup.balance == cprover.Old(backup.balance))
	current.balance = 0
}

func main() {
	reset() // in any state of the package variables (--enforce-contract)
}

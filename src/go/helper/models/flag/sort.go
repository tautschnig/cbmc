// Copyright 2009 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: sortFlags sorts by insertion.

// Package flag overrides sortFlags of the standard library's flag
// (go1.27), whose source is the model otherwise: it sorts by insertion
// rather than with slices.SortFunc, whose pattern-defeating quicksort
// symbolic execution unwinds into a far larger program (flag.Parse of an
// arbitrary command line ran out of memory printing the usage). The
// result is the same: the names of the flags are distinct.
package flag

func sortFlags(flags map[string]*Flag) []*Flag {
	result := make([]*Flag, len(flags))
	i := 0
	for _, f := range flags {
		result[i] = f
		i++
	}
	for i := 1; i < len(result); i++ {
		for j := i; j > 0 && result[j].Name < result[j-1].Name; j-- {
			result[j], result[j-1] = result[j-1], result[j]
		}
	}
	return result
}

// Copyright 2011 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: the loop of NewEncoding unrolled.

// Package base32 overrides NewEncoding of the standard library's
// encoding/base32 (go1.27), whose source is the model otherwise: the same
// code with its loop over the 32 symbols unrolled, so that the package's
// initialisation (StdEncoding, HexEncoding) needs no unwinding.
package base32

// NewEncoding returns a new padded Encoding defined by the given alphabet,
// which must be a 32-byte string that contains unique byte values and
// does not contain the padding character or CR / LF ('\r', '\n').
func NewEncoding(encoder string) *Encoding {
	if len(encoder) != 32 {
		panic("encoding alphabet is not 32-bytes long")
	}

	e := new(Encoding)
	e.padChar = StdPadding
	copy(e.encode[:], encoder)
	copy(e.decodeMap[:], decodeMapInitialize)

	symbol(e, encoder[0], 0)
	symbol(e, encoder[1], 1)
	symbol(e, encoder[2], 2)
	symbol(e, encoder[3], 3)
	symbol(e, encoder[4], 4)
	symbol(e, encoder[5], 5)
	symbol(e, encoder[6], 6)
	symbol(e, encoder[7], 7)
	symbol(e, encoder[8], 8)
	symbol(e, encoder[9], 9)
	symbol(e, encoder[10], 10)
	symbol(e, encoder[11], 11)
	symbol(e, encoder[12], 12)
	symbol(e, encoder[13], 13)
	symbol(e, encoder[14], 14)
	symbol(e, encoder[15], 15)
	symbol(e, encoder[16], 16)
	symbol(e, encoder[17], 17)
	symbol(e, encoder[18], 18)
	symbol(e, encoder[19], 19)
	symbol(e, encoder[20], 20)
	symbol(e, encoder[21], 21)
	symbol(e, encoder[22], 22)
	symbol(e, encoder[23], 23)
	symbol(e, encoder[24], 24)
	symbol(e, encoder[25], 25)
	symbol(e, encoder[26], 26)
	symbol(e, encoder[27], 27)
	symbol(e, encoder[28], 28)
	symbol(e, encoder[29], 29)
	symbol(e, encoder[30], 30)
	symbol(e, encoder[31], 31)
	return e
}

// symbol is an iteration of the loop of the real NewEncoding.
func symbol(e *Encoding, c byte, i int) {
	// Note: While we document that the alphabet cannot contain
	// the padding character, we do not enforce it since we do not know
	// if the caller intends to switch the padding from StdPadding later.
	switch {
	case c == '\n' || c == '\r':
		panic("encoding alphabet contains newline character")
	case e.decodeMap[c] != invalidIndex:
		panic("encoding alphabet includes duplicate symbols")
	}
	e.decodeMap[c] = uint8(i)
}

package rt

// Checks of the decoding of runes against package utf8.

import (
	"testing"
	"unicode/utf8"
)

// DecodeRune and DecodeLastRune decode as package utf8 does (range, and
// regexp backwards).
func TestDecodeRunes(t *testing.T) {
	interesting := []byte{0x00, 'a', 0x7F, 0x80, 0x8F, 0x90, 0x9F, 0xA0, 0xBF,
		0xC0, 0xC1, 0xC2, 0xDF, 0xE0, 0xED, 0xEF, 0xF0, 0xF4, 0xF5, 0xFF}
	var check func(prefix []byte)
	check = func(prefix []byte) {
		s := string(prefix)
		for i := 0; i < len(s); i++ {
			r, size := DecodeRune(s, i)
			wr, wsize := utf8.DecodeRuneInString(s[i:])
			if r != wr || size != wsize {
				t.Fatalf("DecodeRune(%q, %d) = %U %d, want %U %d", s, i, r, size,
					wr, wsize)
			}
		}
		for end := 1; end <= len(s); end++ {
			r, size := DecodeLastRune(s, end)
			wr, wsize := utf8.DecodeLastRuneInString(s[:end])
			if r != wr || size != wsize {
				t.Fatalf("DecodeLastRune(%q, %d) = %U %d, want %U %d", s, end, r,
					size, wr, wsize)
			}
		}
		if len(prefix) < 5 {
			for _, b := range interesting {
				check(append(prefix, b))
			}
		}
	}
	check(nil)
}

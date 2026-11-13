// More standard-library packages from source: crypto (the registry of
// hashes), hash/crc32 (portable), image, image/color and net/textproto.
package main

import (
	"bufio"
	"crypto"
	"cprover"
	"hash/crc32"
	"image"
	"image/color"
	"net/textproto"
	"strings"
)

func main() {
	cprover.Assert(crc32.ChecksumIEEE([]byte("a")) == 0xe8b7be43, "crc32")
	cprover.Assert(crypto.SHA256.Size() == 32, "hash size")
	cprover.Assert(!crypto.SHA256.Available(), "not registered")
	img := image.NewRGBA(image.Rect(0, 0, 2, 2))
	img.Set(1, 1, color.RGBA{R: 255, A: 255})
	r, _, _, a := img.At(1, 1).RGBA()
	cprover.Assert(r == 0xffff && a == 0xffff, "pixel")
	cprover.Assert(textproto.TrimString("  x ") == "x", "trim")
	tp := textproto.NewReader(bufio.NewReader(strings.NewReader("A: b\r\n\r\n")))
	h, err := tp.ReadMIMEHeader()
	cprover.Assert(err == nil && h.Get("A") == "b", "header")
	cprover.Assert(h.Get("A") == "c", "should fail")
}

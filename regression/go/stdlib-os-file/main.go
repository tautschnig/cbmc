// Operations on files succeed or fail arbitrarily, with the results that
// package os documents; a closed file stays closed.
package main

import (
	"cprover"
	"errors"
	"fmt"
	"io"
	"io/fs"
	"os"
)

func main() {
	f, err := os.Open("data.txt")
	if err != nil {
		cprover.Assert(f == nil, "no file on error")
		var pe *fs.PathError
		cprover.Assert(errors.As(err, &pe) && pe.Op == "open", "path error")
		cprover.Assert(!os.IsNotExist(err), "may not exist")
		return
	}
	cprover.Assert(f.Name() == "data.txt", "name")
	buf := make([]byte, 4)
	n, err := f.Read(buf)
	cprover.Assert(0 <= n && n <= 4, "count")
	cprover.Assert(err == nil || n == 0, "error only without data")
	cprover.Assert(n > 0 || err != nil, "progress or error")
	cprover.Assert(err != io.EOF || n == 0, "end of file")
	cprover.Assert(n != 4 || buf[0] != 'x', "contents arbitrary")

	m, err := fmt.Fprintf(f, "%d", n)
	cprover.Assert(err != nil || m >= 0, "written")

	f.Close()
	err = f.Close()
	cprover.Assert(errors.Is(err, os.ErrClosed), "closed twice")
	_, err = f.Write([]byte("x"))
	cprover.Assert(errors.Is(err, os.ErrClosed), "write after close")

	var nilFile *os.File
	_, err = nilFile.Read(buf)
	cprover.Assert(err == os.ErrInvalid, "nil file")

	info, err := os.Stat("dir/data.txt")
	if err == nil {
		cprover.Assert(info.Name() == "data.txt", "base name")
		cprover.Assert(info.Size() >= 0, "size")
	}
}

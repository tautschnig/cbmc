// Copyright 2009 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: the attributes of files are arbitrary.

package os

import (
	"io/fs"
	"time"
)

// A fileStat is the implementation of FileInfo returned by Stat and Lstat,
// and of DirEntry: a file of the given name whose other attributes are
// arbitrary.
type fileStat struct {
	name    string
	size    int64
	mode    FileMode
	modTime time.Time
	dev     uint64
	ino     uint64
}

// newFileStat describes the file name with arbitrary attributes.
func newFileStat(name string) *fileStat {
	size := nondet[int64]()
	assume(size >= 0)
	sec, nsec := nondet[int64](), nondet[int64]()
	assume(0 <= nsec && nsec < 1e9)
	return &fileStat{name: name, size: size, mode: nondet[FileMode](),
		modTime: time.Unix(sec, nsec), dev: nondet[uint64](),
		ino: nondet[uint64]()}
}

func (fs *fileStat) Name() string       { return fs.name }
func (fs *fileStat) IsDir() bool        { return fs.Mode().IsDir() }
func (fs *fileStat) Size() int64        { return fs.size }
func (fs *fileStat) Mode() FileMode     { return fs.mode }
func (fs *fileStat) ModTime() time.Time { return fs.modTime }

// Sys returns the underlying data source, which is not modelled: nil.
func (fs *fileStat) Sys() any { return nil }

// Type returns the type bits of the entry (as a DirEntry).
func (fs *fileStat) Type() FileMode { return fs.mode.Type() }

// Info returns the FileInfo of the entry (as a DirEntry).
func (fs *fileStat) Info() (FileInfo, error) {
	if fails() {
		return nil, pathError("lstat", fs.name)
	}
	return fs, nil
}

// SameFile reports whether fi1 and fi2 describe the same file.
// SameFile only applies to results returned by this package's [Stat].
// It returns false in other cases.
func SameFile(fi1, fi2 FileInfo) bool {
	fs1, ok1 := fi1.(*fileStat)
	fs2, ok2 := fi2.(*fileStat)
	if !ok1 || !ok2 {
		return false
	}
	return fs1.dev == fs2.dev && fs1.ino == fs2.ino
}

var _ fs.DirEntry = (*fileStat)(nil)

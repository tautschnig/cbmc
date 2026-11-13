// Copyright 2009 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: the operations on files have arbitrary
// results (see error.go).

package os

import (
	"io"
	"io/fs"
	"sync/atomic"
	"time"
)

// PathSeparator is the separator of path names.
const PathSeparator = '/'

// The file modes.
type FileMode = fs.FileMode

// A FileInfo describes a file and is returned by [Stat] and [Lstat].
type FileInfo = fs.FileInfo

// A DirEntry is an entry read from a directory.
type DirEntry = fs.DirEntry

// File represents an open file descriptor: its name, its number, and
// whether it is closed. Its contents are arbitrary.
//
// The methods of File are safe for concurrent use.
type File struct {
	name   string
	fd     uintptr
	closed atomic.Bool
}

// Stdin, Stdout, and Stderr are open Files pointing to the standard input,
// standard output, and standard error file descriptors.
var (
	Stdin  = &File{name: "/dev/stdin", fd: 0}
	Stdout = &File{name: "/dev/stdout", fd: 1}
	Stderr = &File{name: "/dev/stderr", fd: 2}
)

// NewFile returns a new [File] with the given file descriptor and name.
// The returned value will be nil if fd is not a valid file descriptor.
func NewFile(fd uintptr, name string) *File {
	if int(fd) < 0 {
		return nil
	}
	return &File{name: name, fd: fd}
}

// open is an arbitrary result of opening the file name with operation
// op.
func open(op, name string) (*File, error) {
	if fails() {
		return nil, pathError(op, name)
	}
	fd := nondet[int]()
	assume(fd >= 0)
	return &File{name: name, fd: uintptr(fd)}, nil
}

// Open opens the named file for reading.
func Open(name string) (*File, error) {
	return open("open", name)
}

// Create creates or truncates the named file.
func Create(name string) (*File, error) {
	return open("open", name)
}

// OpenFile is the generalized open call.
func OpenFile(name string, flag int, perm FileMode) (*File, error) {
	return open("open", name)
}

// CreateTemp creates a new temporary file in the directory dir, opens it
// for reading and writing, and returns the resulting file: its name is
// arbitrary.
func CreateTemp(dir, pattern string) (*File, error) {
	return open("createtemp", text())
}

// MkdirTemp creates a new temporary directory in the directory dir and
// returns its pathname: an arbitrary string.
func MkdirTemp(dir, pattern string) (string, error) {
	if fails() {
		return "", pathError("mkdirtemp", dir)
	}
	return text(), nil
}

// Pipe returns a connected pair of Files; reads from r return bytes
// written to w (which are arbitrary here).
func Pipe() (r *File, w *File, err error) {
	if fails() {
		return nil, nil, NewSyscallError("pipe2", errno())
	}
	r, _ = open("pipe", "|0")
	w, _ = open("pipe", "|1")
	return r, w, nil
}

// checkValid checks whether f is valid for use, as the real one does.
func (f *File) checkValid(op string) error {
	if f == nil {
		return ErrInvalid
	}
	if f.closed.Load() {
		return &PathError{Op: op, Path: f.name, Err: ErrClosed}
	}
	return nil
}

// Name returns the name of the file as presented to Open.
func (f *File) Name() string { return f.name }

// Fd returns the integer Unix file descriptor referencing the open file.
func (f *File) Fd() uintptr {
	if f == nil {
		return ^(uintptr(0))
	}
	return f.fd
}

// Close closes the [File], rendering it unusable for I/O.
func (f *File) Close() error {
	if f == nil {
		return ErrInvalid
	}
	if !f.closed.CompareAndSwap(false, true) {
		return &PathError{Op: "close", Path: f.name, Err: ErrClosed}
	}
	return result("close", f.name)
}

// fill stores arbitrary bytes in b.
func fill(b []byte) {
	s := nondet[string]()
	assume(len(s) == len(b))
	copy(b, s)
}

// Read reads up to len(b) bytes from the File and stores them in b. It
// returns the number of bytes read and any error encountered. At end of
// file, Read returns 0, io.EOF.
func (f *File) Read(b []byte) (n int, err error) {
	if err := f.checkValid("read"); err != nil {
		return 0, err
	}
	if len(b) == 0 {
		return 0, nil
	}
	n = nondet[int]()
	assume(0 <= n && n <= len(b))
	fill(b[:n])
	if n > 0 {
		return n, nil
	}
	if nondet[bool]() {
		return 0, io.EOF
	}
	return 0, pathError("read", f.name)
}

// ReadAt reads len(b) bytes from the File starting at byte offset off.
// It returns the number of bytes read and the error, if any.
// ReadAt always returns a non-nil error when n < len(b).
// At end of file, that error is io.EOF.
func (f *File) ReadAt(b []byte, off int64) (n int, err error) {
	if err := f.checkValid("read"); err != nil {
		return 0, err
	}
	if off < 0 {
		return 0, &PathError{Op: "readat", Path: f.name, Err: errNegativeOffset}
	}
	n = nondet[int]()
	assume(0 <= n && n <= len(b))
	fill(b[:n])
	if n == len(b) {
		return n, nil
	}
	if nondet[bool]() {
		return n, io.EOF
	}
	return n, pathError("read", f.name)
}

var errNegativeOffset = errorString("negative offset")
var errWriteAtInAppendMode = errorString("os: invalid use of WriteAt on file opened with O_APPEND")

type errorString string

func (e errorString) Error() string { return string(e) }

// write is the result of writing n bytes to f with operation op: all of
// them, or fewer and an error.
func (f *File) write(op string, n int) (int, error) {
	if err := f.checkValid(op); err != nil {
		return 0, err
	}
	if !fails() {
		return n, nil
	}
	m := nondet[int]()
	assume(0 <= m && m < n || m == 0)
	return m, pathError(op, f.name)
}

// Write writes len(b) bytes from b to the File.
// It returns the number of bytes written and an error, if any.
// Write returns a non-nil error when n != len(b).
func (f *File) Write(b []byte) (n int, err error) {
	return f.write("write", len(b))
}

// WriteString is like Write, but writes the contents of string s rather than
// a slice of bytes.
func (f *File) WriteString(s string) (n int, err error) {
	return f.write("write", len(s))
}

// WriteAt writes len(b) bytes to the File starting at byte offset off.
func (f *File) WriteAt(b []byte, off int64) (n int, err error) {
	if err := f.checkValid("write"); err != nil {
		return 0, err
	}
	if off < 0 {
		return 0, &PathError{Op: "writeat", Path: f.name, Err: errNegativeOffset}
	}
	if nondet[bool]() { // opened with O_APPEND
		return 0, errWriteAtInAppendMode
	}
	return f.write("write", len(b))
}

// ReadFrom implements io.ReaderFrom: it reads r until EOF or an error,
// writing what it reads to f.
func (f *File) ReadFrom(r io.Reader) (n int64, err error) {
	if err := f.checkValid("write"); err != nil {
		return 0, err
	}
	return io.Copy(fileWithoutReadFrom{File: f}, r)
}

// fileWithoutReadFrom implements all the methods of *File other than
// ReadFrom, so that io.Copy does not call ReadFrom again.
type fileWithoutReadFrom struct {
	noReadFrom
	*File
}

// noReadFrom has a ReadFrom method that conflicts with that of *File.
type noReadFrom struct{}

func (noReadFrom) ReadFrom(io.Reader) (int64, error) {
	panic("can't happen")
}

// WriteTo implements io.WriterTo: it writes what it reads from f to w.
func (f *File) WriteTo(w io.Writer) (n int64, err error) {
	if err := f.checkValid("read"); err != nil {
		return 0, err
	}
	return io.Copy(w, fileWithoutWriteTo{File: f})
}

// fileWithoutWriteTo implements all the methods of *File other than
// WriteTo.
type fileWithoutWriteTo struct {
	noWriteTo
	*File
}

// noWriteTo has a WriteTo method that conflicts with that of *File.
type noWriteTo struct{}

func (noWriteTo) WriteTo(io.Writer) (int64, error) {
	panic("can't happen")
}

// Seek sets the offset for the next Read or Write on file to offset.
func (f *File) Seek(offset int64, whence int) (ret int64, err error) {
	if err := f.checkValid("seek"); err != nil {
		return 0, err
	}
	if fails() {
		return 0, pathError("seek", f.name)
	}
	ret = nondet[int64]()
	assume(ret >= 0)
	return ret, nil
}

// Sync commits the current contents of the file to stable storage.
func (f *File) Sync() error {
	if err := f.checkValid("sync"); err != nil {
		return err
	}
	return result("sync", f.name)
}

// Truncate changes the size of the file.
func (f *File) Truncate(size int64) error {
	if err := f.checkValid("truncate"); err != nil {
		return err
	}
	return result("truncate", f.name)
}

// Chmod changes the mode of the file to mode.
func (f *File) Chmod(mode FileMode) error {
	if err := f.checkValid("chmod"); err != nil {
		return err
	}
	return result("chmod", f.name)
}

// Chown changes the numeric uid and gid of the named file.
func (f *File) Chown(uid, gid int) error {
	if err := f.checkValid("chown"); err != nil {
		return err
	}
	return result("chown", f.name)
}

// Chdir changes the current working directory to the file,
// which must be a directory.
func (f *File) Chdir() error {
	if err := f.checkValid("chdir"); err != nil {
		return err
	}
	return result("chdir", f.name)
}

// deadline is the result of setting a deadline of f.
func (f *File) deadline() error {
	if err := f.checkValid("SetDeadline"); err != nil {
		return err
	}
	if nondet[bool]() {
		return ErrNoDeadline
	}
	return nil
}

// SetDeadline sets the read and write deadlines for a File.
func (f *File) SetDeadline(t time.Time) error { return f.deadline() }

// SetReadDeadline sets the deadline for future Read calls.
func (f *File) SetReadDeadline(t time.Time) error { return f.deadline() }

// SetWriteDeadline sets the deadline for any future Write calls.
func (f *File) SetWriteDeadline(t time.Time) error { return f.deadline() }

// Stat returns the [FileInfo] structure describing file.
func (f *File) Stat() (FileInfo, error) {
	if f == nil {
		return nil, ErrInvalid
	}
	if err := f.checkValid("stat"); err != nil {
		return nil, err
	}
	if fails() {
		return nil, pathError("stat", f.name)
	}
	return newFileStat(basename(f.name)), nil
}

// ReadDir reads the contents of the directory associated with the file f
// and returns a slice of [DirEntry] values in directory order.
func (f *File) ReadDir(n int) ([]DirEntry, error) {
	if err := f.checkValid("readdir"); err != nil {
		return nil, err
	}
	names, err := f.readdirnames(n, false)
	entries := make([]DirEntry, len(names))
	for i, name := range names {
		entries[i] = newFileStat(name)
	}
	return entries, err
}

// Readdir reads the contents of the directory associated with file and
// returns a slice of up to n [FileInfo] values, as would be returned
// by [Lstat], in directory order.
func (f *File) Readdir(n int) ([]FileInfo, error) {
	if err := f.checkValid("readdir"); err != nil {
		return nil, err
	}
	names, err := f.readdirnames(n, false)
	infos := make([]FileInfo, len(names))
	for i, name := range names {
		infos[i] = newFileStat(name)
	}
	return infos, err
}

// Readdirnames reads the contents of the directory associated with file
// and returns a slice of up to n names of files in the directory,
// in directory order.
func (f *File) Readdirnames(n int) (names []string, err error) {
	if err := f.checkValid("readdirent"); err != nil {
		return nil, err
	}
	return f.readdirnames(n, false)
}

// readdirnames returns arbitrary names of files in the directory f (sorted
// if sorted), at most n if n > 0, with the error that the real methods
// return: io.EOF for n > 0 at the end of the directory, or an arbitrary
// error after the names read so far.
func (f *File) readdirnames(n int, sorted bool) ([]string, error) {
	names := nondet[[]string]()
	if n > 0 {
		assume(len(names) <= n)
	}
	for i, name := range names {
		assume(len(name) > 0 && name != "." && name != "..")
		if sorted && i > 0 {
			assume(names[i-1] < name)
		}
	}
	if fails() {
		return names, pathError("readdirent", f.name)
	}
	if n > 0 && len(names) == 0 {
		return names, io.EOF
	}
	return names, nil
}

// basename removes trailing slashes and the leading directory name from
// path name, as the real one does.
func basename(name string) string {
	i := len(name) - 1
	// Remove trailing slashes
	for ; i > 0 && name[i] == '/'; i-- {
		name = name[:i]
	}
	// Remove leading directory name
	for i--; i >= 0; i-- {
		if name[i] == '/' {
			name = name[i+1:]
			break
		}
	}
	return name
}

// Stat returns a [FileInfo] describing the named file.
func Stat(name string) (FileInfo, error) {
	if fails() {
		return nil, pathError("stat", name)
	}
	return newFileStat(basename(name)), nil
}

// Lstat returns a [FileInfo] describing the named file. If the file is a
// symbolic link, the returned FileInfo describes the symbolic link.
func Lstat(name string) (FileInfo, error) {
	if fails() {
		return nil, pathError("lstat", name)
	}
	return newFileStat(basename(name)), nil
}

// ReadDir reads the named directory, returning all its directory entries
// sorted by filename.
func ReadDir(name string) ([]DirEntry, error) {
	f, err := Open(name)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	names, err := f.readdirnames(-1, true)
	entries := make([]DirEntry, len(names))
	for i, name := range names {
		entries[i] = newFileStat(name)
	}
	return entries, err
}

// ReadFile reads the named file and returns the contents.
// A successful call returns err == nil, not err == EOF.
func ReadFile(name string) ([]byte, error) {
	data := nondet[[]byte]()
	assume(len(data) <= maxText)
	if fails() {
		return data, pathError("read", name)
	}
	return data, nil
}

// WriteFile writes data to the named file, creating it if necessary.
func WriteFile(name string, data []byte, perm FileMode) error {
	return result("open", name)
}

// Mkdir creates a new directory with the specified name and permission
// bits (before umask).
func Mkdir(name string, perm FileMode) error { return result("mkdir", name) }

// MkdirAll creates a directory named path, along with any necessary
// parents, and returns nil, or else returns an error.
func MkdirAll(path string, perm FileMode) error { return result("mkdir", path) }

// Remove removes the named file or (empty) directory.
func Remove(name string) error { return result("remove", name) }

// RemoveAll removes path and any children it contains.
func RemoveAll(path string) error { return result("unlinkat", path) }

// Rename renames (moves) oldpath to newpath.
func Rename(oldpath, newpath string) error {
	return linkResult("rename", oldpath, newpath)
}

// Link creates newname as a hard link to the oldname file.
func Link(oldname, newname string) error {
	return linkResult("link", oldname, newname)
}

// Symlink creates newname as a symbolic link to oldname.
func Symlink(oldname, newname string) error {
	return linkResult("symlink", oldname, newname)
}

// Readlink returns the destination of the named symbolic link.
func Readlink(name string) (string, error) {
	if fails() {
		return "", pathError("readlink", name)
	}
	return text(), nil
}

// Chdir changes the current working directory to the named directory.
func Chdir(dir string) error { return result("chdir", dir) }

// Chmod changes the mode of the named file to mode.
func Chmod(name string, mode FileMode) error { return result("chmod", name) }

// Chown changes the numeric uid and gid of the named file.
func Chown(name string, uid, gid int) error { return result("chown", name) }

// Lchown changes the numeric uid and gid of the named file, not following
// symbolic links.
func Lchown(name string, uid, gid int) error { return result("lchown", name) }

// Chtimes changes the access and modification times of the named file.
func Chtimes(name string, atime time.Time, mtime time.Time) error {
	return result("chtimes", name)
}

// Truncate changes the size of the named file.
func Truncate(name string, size int64) error { return result("truncate", name) }

// IsPathSeparator reports whether c is a directory separator character.
func IsPathSeparator(c uint8) bool {
	return PathSeparator == c
}

// Getwd returns an absolute path name corresponding to the current
// directory.
func Getwd() (dir string, err error) {
	if fails() {
		return "", NewSyscallError("getwd", errno())
	}
	return text(), nil
}

// TempDir returns the default directory to use for temporary files:
// $TMPDIR if non-empty, else /tmp.
func TempDir() string {
	dir := Getenv("TMPDIR")
	if dir == "" {
		dir = "/tmp"
	}
	return dir
}

// UserHomeDir returns the current user's home directory: $HOME.
func UserHomeDir() (string, error) {
	v := Getenv("HOME")
	if v == "" {
		return "", errorString("$HOME is not defined")
	}
	return v, nil
}

// UserCacheDir returns the default root directory to use for user-specific
// cached data: $XDG_CACHE_HOME, or $HOME/.cache.
func UserCacheDir() (string, error) {
	dir := Getenv("XDG_CACHE_HOME")
	if dir == "" {
		dir = Getenv("HOME")
		if dir == "" {
			return "", errorString("neither $XDG_CACHE_HOME nor $HOME are defined")
		}
		dir += "/.cache"
	}
	return dir, nil
}

// UserConfigDir returns the default root directory to use for
// user-specific configuration data: $XDG_CONFIG_HOME, or $HOME/.config.
func UserConfigDir() (string, error) {
	dir := Getenv("XDG_CONFIG_HOME")
	if dir == "" {
		dir = Getenv("HOME")
		if dir == "" {
			return "", errorString("neither $XDG_CONFIG_HOME nor $HOME are defined")
		}
		dir += "/.config"
	}
	return dir, nil
}

// Hostname returns the host name reported by the kernel.
func Hostname() (name string, err error) {
	if fails() {
		return "", NewSyscallError("uname", errno())
	}
	return text(), nil
}

// Executable returns the path name for the executable that started the
// current process.
func Executable() (string, error) {
	if fails() {
		return "", pathError("readlink", "/proc/self/exe")
	}
	return text(), nil
}

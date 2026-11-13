// Copyright 2009 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: commands are not run (see the package
// documentation); the declarations follow exec.go.

// Package exec models the standard library's os/exec (go1.27, Unix).
// Programs are type-checked against the real package (see the helper's
// models.go). A command is not run: it fails to start or succeeds
// arbitrarily (as os.StartProcess's model), exits with an arbitrary
// status (see os.Process.Wait), writes arbitrary bytes to its standard
// output and error, and reads any number of chunks of its standard input
// (of 32 KiB, as io.Copy) before it stops reading. A context of
// CommandContext may cancel it once the context is done. Copies to and
// from the program's readers and writers happen within Wait, in one
// goroutine, rather than in goroutines of their own.
package exec

import (
	"context"
	"cprover"
	"errors"
	"io"
	"io/fs"
	"os"
	"strings"
	"syscall"
	"time"
)

// Error is returned by LookPath when it fails to classify a file as an
// executable.
type Error struct {
	// Name is the file name for which the error occurred.
	Name string
	// Err is the underlying error.
	Err error
}

func (e *Error) Error() string {
	return "exec: " + quote(e.Name) + ": " + e.Err.Error()
}

func (e *Error) Unwrap() error { return e.Err }

// quote is strconv.Quote of s, which is not modelled: an arbitrary text
// (the model's text of errors is not exact).
func quote(s string) string { return text() }

// ErrWaitDelay is returned by Cmd.Wait if the process exits with a
// successful status code but its output pipes are not closed before the
// command's WaitDelay expires.
var ErrWaitDelay = errors.New("exec: WaitDelay expired before I/O complete")

// ErrDot indicates that a path lookup resolved to an executable in the
// current directory due to ‘.’ being in the path, either implicitly or
// explicitly.
var ErrDot = errors.New("cannot run executable found relative to current directory")

// ErrNotFound is the error resulting if a path search failed to find an
// executable file.
var ErrNotFound = errors.New("executable file not found in $PATH")

// Cmd represents an external command being prepared or run.
type Cmd struct {
	Path         string
	Args         []string
	Env          []string
	Dir          string
	Stdin        io.Reader
	Stdout       io.Writer
	Stderr       io.Writer
	ExtraFiles   []*os.File
	SysProcAttr  *syscall.SysProcAttr
	Process      *os.Process
	ProcessState *os.ProcessState
	ctx          context.Context
	Err          error // LookPath error, if any.
	Cancel       func() error
	WaitDelay    time.Duration

	// The pipes of StdinPipe, StdoutPipe and StderrPipe, closed by Wait.
	parentIOPipes []io.Closer
	// Whether the outputs are pipes (the program reads them, not Wait).
	stdoutPipe, stderrPipe bool
	lookPathErr            error
}

// text is an arbitrary string, of at most 4 GiB (as the text of package
// fmt's model).
func text() string {
	s := cprover.Nondet[string]()
	cprover.Assume(len(s) <= 1<<32)
	return s
}

// Command returns the Cmd struct to execute the named program with the
// given arguments.
func Command(name string, arg ...string) *Cmd {
	cmd := &Cmd{
		Path: name,
		Args: append([]string{name}, arg...),
	}
	if !strings.Contains(name, "/") {
		if lp, err := LookPath(name); err != nil {
			cmd.Err = err
		} else {
			cmd.Path = lp
		}
	}
	return cmd
}

// CommandContext is like Command but includes a context. The context is
// used to interrupt the process (by calling cmd.Cancel, by default
// cmd.Process.Kill) if the context becomes done before the command
// completes on its own.
func CommandContext(ctx context.Context, name string, arg ...string) *Cmd {
	if ctx == nil {
		panic("nil Context")
	}
	cmd := Command(name, arg...)
	cmd.ctx = ctx
	cmd.Cancel = func() error {
		return cmd.Process.Kill()
	}
	return cmd
}

// LookPath searches for an executable named file in the directories named
// by the PATH environment variable: here, it finds an arbitrary path or
// none. A file name that contains a slash is tried directly.
func LookPath(file string) (string, error) {
	if strings.Contains(file, "/") {
		if cprover.Nondet[bool]() {
			return "", &Error{file, fs.ErrNotExist}
		}
		return file, nil
	}
	switch cprover.Nondet[int]() {
	case 0:
		return "", &Error{file, ErrNotFound}
	case 1:
		// Found relative to the current directory.
		path := text()
		return path, &Error{file, ErrDot}
	default:
		return text(), nil
	}
}

// String returns a human-readable description of c.
func (c *Cmd) String() string {
	if c.Err != nil || c.lookPathErr != nil {
		// failed to resolve path; report the original requested path (plus args)
		return strings.Join(c.Args, " ")
	}
	// report the exact executable path (plus args)
	b := new(strings.Builder)
	b.WriteString(c.Path)
	for _, a := range c.Args[1:] {
		b.WriteByte(' ')
		b.WriteString(a)
	}
	return b.String()
}

// Environ returns a copy of the environment in which the command would be
// run as it is currently configured: arbitrary strings.
func (c *Cmd) Environ() []string {
	return cprover.Nondet[[]string]()
}

// Run starts the specified command and waits for it to complete.
func (c *Cmd) Run() error {
	if err := c.Start(); err != nil {
		return err
	}
	return c.Wait()
}

// Start starts the specified command but does not wait for it to
// complete.
func (c *Cmd) Start() error {
	if c.Path == "" && c.Err == nil && c.lookPathErr == nil {
		c.Err = errors.New("exec: no command")
	}
	if c.Err != nil || c.lookPathErr != nil {
		if c.lookPathErr != nil {
			return c.lookPathErr
		}
		return c.Err
	}
	if c.Cancel != nil && c.ctx == nil {
		return errors.New("exec: command with a non-nil Cancel was not created with CommandContext")
	}
	if c.ctx != nil {
		if err := c.ctx.Err(); err != nil {
			return err
		}
	}
	if c.Process != nil {
		return errors.New("exec: already started")
	}
	p, err := os.StartProcess(c.Path, c.Args, &os.ProcAttr{Dir: c.Dir,
		Env: c.Env, Files: c.ExtraFiles, Sys: c.SysProcAttr})
	if err != nil {
		return err
	}
	c.Process = p
	return nil
}

// An ExitError reports an unsuccessful exit by a command.
type ExitError struct {
	*os.ProcessState

	// Stderr holds a subset of the standard error output from the
	// Cmd.Output method if standard error was not otherwise being
	// collected.
	Stderr []byte
}

func (e *ExitError) Error() string {
	return e.ProcessState.String()
}

// output writes an arbitrary output of the command to w, and returns the
// error of the write, if any.
func output(w io.Writer) error {
	if w == nil {
		return nil
	}
	// At most 4 GiB (as the text of fmt's model), so that collecting it
	// (Output) does not exceed the length of slices.
	b := cprover.Nondet[[]byte]()
	cprover.Assume(len(b) <= 1<<32)
	if len(b) == 0 {
		return nil
	}
	_, err := w.Write(b)
	return err
}

// input reads any number of chunks from r (the command then stops reading,
// or reaches the end), and returns the error of the reads, if any other
// than io.EOF.
func input(r io.Reader) error {
	if r == nil {
		return nil
	}
	buf := make([]byte, 32*1024)
	for cprover.Nondet[bool]() {
		if _, err := r.Read(buf); err != nil {
			if err == io.EOF {
				return nil
			}
			return err
		}
	}
	return nil
}

// Wait waits for the command to exit and waits for any copying to stdin
// or copying from stdout or stderr to complete.
func (c *Cmd) Wait() error {
	if c.Process == nil {
		return errors.New("exec: not started")
	}
	if c.ProcessState != nil {
		return errors.New("exec: Wait was already called")
	}

	// The context may be done before the command ends, which cancels it.
	var watchErr error
	if c.ctx != nil && c.ctx.Err() != nil && cprover.Nondet[bool]() {
		if err := c.Cancel(); err == nil {
			watchErr = c.ctx.Err()
		} else if !errors.Is(err, os.ErrProcessDone) {
			watchErr = wrappedError{prefix: "exec: canceling Cmd", err: err}
		}
	}

	// The copies (gc's goroutines of Start).
	var copyErr error
	if _, ok := c.Stdin.(*os.File); !ok {
		copyErr = input(c.Stdin)
	}
	if _, ok := c.Stdout.(*os.File); !ok && !c.stdoutPipe {
		if err := output(c.Stdout); copyErr == nil {
			copyErr = err
		}
	}
	if _, ok := c.Stderr.(*os.File); !ok && !c.stderrPipe {
		if err := output(c.Stderr); copyErr == nil {
			copyErr = err
		}
	}

	state, err := c.Process.Wait()
	if err == nil && !state.Success() {
		err = &ExitError{ProcessState: state}
	}
	c.ProcessState = state
	if err == nil && watchErr != nil {
		err = watchErr
	}
	if err == nil {
		err = copyErr
	}
	for _, p := range c.parentIOPipes {
		p.Close()
	}
	c.parentIOPipes = nil
	return err
}

// wrappedError wraps an error without relying on fmt.Errorf.
type wrappedError struct {
	prefix string
	err    error
}

func (w wrappedError) Error() string {
	return w.prefix + ": " + w.err.Error()
}

func (w wrappedError) Unwrap() error {
	return w.err
}

// Output runs the command and returns its standard output.
func (c *Cmd) Output() ([]byte, error) {
	if c.Stdout != nil {
		return nil, errors.New("exec: Stdout already set")
	}
	var stdout strings.Builder
	c.Stdout = &stdout
	captureErr := c.Stderr == nil
	var stderr strings.Builder
	if captureErr {
		c.Stderr = &stderr
	}
	err := c.Run()
	if err != nil && captureErr {
		if ee, ok := err.(*ExitError); ok {
			ee.Stderr = []byte(stderr.String())
		}
	}
	return []byte(stdout.String()), err
}

// CombinedOutput runs the command and returns its combined standard
// output and standard error.
func (c *Cmd) CombinedOutput() ([]byte, error) {
	if c.Stdout != nil {
		return nil, errors.New("exec: Stdout already set")
	}
	if c.Stderr != nil {
		return nil, errors.New("exec: Stderr already set")
	}
	var b strings.Builder
	c.Stdout = &b
	c.Stderr = &b
	err := c.Run()
	return []byte(b.String()), err
}

// StdinPipe returns a pipe that will be connected to the command's
// standard input when the command starts.
func (c *Cmd) StdinPipe() (io.WriteCloser, error) {
	if c.Stdin != nil {
		return nil, errors.New("exec: Stdin already set")
	}
	if c.Process != nil {
		return nil, errors.New("exec: StdinPipe after process started")
	}
	pr, pw, err := os.Pipe()
	if err != nil {
		return nil, err
	}
	c.Stdin = pr
	c.parentIOPipes = append(c.parentIOPipes, pw)
	return pw, nil
}

// StdoutPipe returns a pipe that will be connected to the command's
// standard output when the command starts.
func (c *Cmd) StdoutPipe() (io.ReadCloser, error) {
	if c.Stdout != nil {
		return nil, errors.New("exec: Stdout already set")
	}
	if c.Process != nil {
		return nil, errors.New("exec: StdoutPipe after process started")
	}
	pr, pw, err := os.Pipe()
	if err != nil {
		return nil, err
	}
	c.Stdout = pw
	c.stdoutPipe = true
	c.parentIOPipes = append(c.parentIOPipes, pr)
	return pr, nil
}

// StderrPipe returns a pipe that will be connected to the command's
// standard error when the command starts.
func (c *Cmd) StderrPipe() (io.ReadCloser, error) {
	if c.Stderr != nil {
		return nil, errors.New("exec: Stderr already set")
	}
	if c.Process != nil {
		return nil, errors.New("exec: StderrPipe after process started")
	}
	pr, pw, err := os.Pipe()
	if err != nil {
		return nil, err
	}
	c.Stderr = pw
	c.stderrPipe = true
	c.parentIOPipes = append(c.parentIOPipes, pr)
	return pr, nil
}

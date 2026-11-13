// Copyright 2009 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: processes are not run; their results
// are arbitrary.

package os

import (
	"strconv"
	"syscall"
	"time"
)

// A Signal represents an operating system signal.
type Signal interface {
	String() string
	Signal() // to distinguish from other Stringers
}

// The only signal values guaranteed to be present in the os package on all
// systems are os.Interrupt (send the process an interrupt) and os.Kill
// (force the process to exit).
var (
	Interrupt Signal = syscall.SIGINT
	Kill      Signal = syscall.SIGKILL
)

// ProcAttr holds the attributes that will be applied to a new process
// started by StartProcess.
type ProcAttr struct {
	Dir   string
	Env   []string
	Files []*File
	Sys   *syscall.SysProcAttr
}

// Process stores the information about a process created by
// [StartProcess]: here, a process that is not run, whose identity and
// end are arbitrary.
type Process struct {
	Pid  int
	done bool
}

// ProcessState stores information about a process, as reported by Wait:
// its identity and a wait status (exit code or signal).
type ProcessState struct {
	pid    int
	status syscall.WaitStatus
	user   time.Duration
	system time.Duration
}

// newProcess is a process of an arbitrary positive identity.
func newProcess() *Process {
	pid := nondet[int]()
	assume(pid > 0)
	return &Process{Pid: pid}
}

// StartProcess starts a new process with the program, arguments and
// attributes specified by name, argv and attr: here, it fails or succeeds
// arbitrarily.
func StartProcess(name string, argv []string, attr *ProcAttr) (*Process, error) {
	if fails() {
		return nil, &PathError{Op: "fork/exec", Path: name, Err: errno()}
	}
	return newProcess(), nil
}

// FindProcess looks for a running process by its pid. On Unix systems,
// FindProcess always succeeds and returns a Process for the given pid.
func FindProcess(pid int) (*Process, error) {
	return &Process{Pid: pid}, nil
}

// Kill causes the [Process] to exit immediately.
func (p *Process) Kill() error {
	return p.Signal(Kill)
}

// Signal sends a signal to the [Process]: it fails arbitrarily, and with
// ErrProcessDone after Wait returned.
func (p *Process) Signal(sig Signal) error {
	if p == nil {
		return ErrInvalid
	}
	if p.done {
		return ErrProcessDone
	}
	if fails() {
		return NewSyscallError("kill", errno())
	}
	return nil
}

// Release releases any resources associated with the [Process] p.
func (p *Process) Release() error {
	return nil
}

// Wait waits for the [Process] to exit, and then returns a ProcessState
// describing its status and an error, if any: an arbitrary status.
func (p *Process) Wait() (*ProcessState, error) {
	if p.done || fails() {
		return nil, NewSyscallError("wait", errno())
	}
	p.done = true
	return newProcessState(p.Pid), nil
}

// newProcessState is the state of the ended process pid: exited with an
// arbitrary code, or killed by an arbitrary signal (a wait status as
// Linux's).
func newProcessState(pid int) *ProcessState {
	var status syscall.WaitStatus
	if nondet[bool]() {
		code := nondet[uint32]()
		assume(code <= 0xff)
		status = syscall.WaitStatus(code << 8)
	} else {
		sig := nondet[uint32]()
		assume(1 <= sig && sig < 0x7f)
		status = syscall.WaitStatus(sig)
	}
	user, system := nondet[time.Duration](), nondet[time.Duration]()
	assume(user >= 0 && system >= 0)
	return &ProcessState{pid: pid, status: status, user: user,
		system: system}
}

func (p *ProcessState) exited() bool  { return p.status&0x7f == 0 }
func (p *ProcessState) exitCode() int { return int(p.status>>8) & 0xff }

// Pid returns the process id of the exited process.
func (p *ProcessState) Pid() int { return p.pid }

// Exited reports whether the program has exited.
func (p *ProcessState) Exited() bool { return p.exited() }

// Success reports whether the program exited successfully.
func (p *ProcessState) Success() bool {
	return p.exited() && p.exitCode() == 0
}

// ExitCode returns the exit code of the exited process, or -1 if the
// process hasn't exited or was terminated by a signal.
func (p *ProcessState) ExitCode() int {
	if p == nil || !p.exited() {
		return -1
	}
	return p.exitCode()
}

// Sys returns system-dependent exit information about the process: a
// syscall.WaitStatus.
func (p *ProcessState) Sys() any { return p.status }

// UserTime returns the user CPU time of the exited process and its
// children.
func (p *ProcessState) UserTime() time.Duration { return p.user }

// SystemTime returns the system CPU time of the exited process and its
// children.
func (p *ProcessState) SystemTime() time.Duration { return p.system }

// String describes the state: "exit status N", or "signal: " and the name
// of the signal, which is not modelled.
func (p *ProcessState) String() string {
	if p == nil {
		return "<nil>"
	}
	if p.exited() {
		return "exit status " + strconv.Itoa(p.exitCode())
	}
	return "signal: " + text()
}

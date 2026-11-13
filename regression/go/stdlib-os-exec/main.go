// Package os/exec: commands are not run; they fail to start, or exit with
// an arbitrary status after writing arbitrary output and reading any
// number of chunks of their input.
package main

import (
	"bytes"
	"context"
	"cprover"
	"errors"
	"io"
	"os"
	"os/exec"
)

type counting struct{ n int }

func (c *counting) Read(p []byte) (int, error) {
	c.n++
	if c.n > 2 {
		return 0, io.EOF
	}
	return copy(p, "ab"), nil
}

func main() {
	cmd := exec.Command("ls", "-l")
	cmd.Dir = "/tmp"
	var out bytes.Buffer
	cmd.Stdout = &out
	in := &counting{}
	cmd.Stdin = in
	err := cmd.Run()
	var ee *exec.ExitError
	if errors.As(err, &ee) {
		cprover.Assert(!ee.Success(), "exit error means failure")
		cprover.Assert(ee.ExitCode() != 0 || !ee.Exited(), "nonzero code or signal")
	}
	if err == nil {
		cprover.Assert(cmd.ProcessState.Success(), "success")
	}
	cprover.Assert(in.n <= 3, "reads until EOF at most")
	cprover.Assert(exec.Command("/bin/ls", "-l").String() == "/bin/ls -l", "string")

	c2 := exec.Command("sh")
	c2.Stdout = os.Stdout
	_, err = c2.Output()
	cprover.Assert(err != nil, "stdout already set")
	cprover.Assert(c2.Wait() != nil, "not started")

	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	err = exec.CommandContext(ctx, "/bin/true").Run()
	cprover.Assert(errors.Is(err, context.Canceled), "cancelled before start")

	cprover.Assert(out.Len() == 0, "should fail: output arbitrary")
}

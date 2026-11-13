// Package log/slog from source: the text handler's output, without the time.
package main

import (
	"bytes"
	"cprover"
	"log/slog"
)

func main() {
	var buf bytes.Buffer
	l := slog.New(slog.NewTextHandler(&buf, &slog.HandlerOptions{
		ReplaceAttr: func(groups []string, a slog.Attr) slog.Attr {
			if a.Key == slog.TimeKey {
				return slog.Attr{}
			}
			return a
		}}))
	l.Info("hi", "n", 1)
	cprover.Assert(buf.String() == "level=INFO msg=hi n=1\n", "text")
	cprover.Assert(buf.String() == "level=INFO msg=hi n=2\n", "should fail")
}

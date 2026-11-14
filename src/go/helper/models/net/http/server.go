// Copyright 2009 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: ServeMux registers literal path
// patterns only; serving is not modelled.

package http

import (
	"cprover"
	"cprover/rt"
	"errors"
	"path"
	"strings"
	"sync"
)

// A Handler responds to an HTTP request.
type Handler interface {
	ServeHTTP(ResponseWriter, *Request)
}

// The HandlerFunc type is an adapter to allow the use of ordinary
// functions as HTTP handlers.
type HandlerFunc func(ResponseWriter, *Request)

// ServeHTTP calls f(w, r).
func (f HandlerFunc) ServeHTTP(w ResponseWriter, r *Request) {
	f(w, r)
}

// ServeMux is an HTTP request multiplexer: here, a registry of the
// handlers of patterns that are literal paths ("/", "/a", "/a/").
// Patterns with methods, hosts or wildcards are reported where they are
// registered, as is serving (ServeHTTP, Handler).
type ServeMux struct {
	mu       sync.RWMutex
	handlers map[string]Handler
}

// NewServeMux allocates and returns a new [ServeMux].
func NewServeMux() *ServeMux {
	return &ServeMux{}
}

// DefaultServeMux is the default [ServeMux] used by [Serve].
var DefaultServeMux = &defaultServeMux

var defaultServeMux ServeMux

// register registers handler for pattern, which must be a literal path.
// Two literal paths conflict exactly if they are equal (Go 1.22's rules).
func (mux *ServeMux) register(pattern string, handler Handler) {
	if pattern == "" {
		panic("http: invalid pattern")
	}
	if handler == nil {
		panic("http: nil handler")
	}
	if f, ok := handler.(HandlerFunc); ok && f == nil {
		panic("http: nil handler")
	}
	if pattern[0] != '/' || strings.ContainsAny(pattern, "{} \t%") ||
		!clean(pattern) {
		rt.Unsupported("net/http: a pattern other than a clean literal path")
	}
	mux.mu.Lock()
	defer mux.mu.Unlock()
	if _, exists := mux.handlers[pattern]; exists {
		// The text names where both were registered, which is not
		// modelled.
		msg := cprover.Nondet[string]()
		cprover.Assume(len(msg) <= 1<<32)
		panic(errors.New(msg))
	}
	if mux.handlers == nil {
		mux.handlers = map[string]Handler{}
	}
	mux.handlers[pattern] = handler
}

// clean reports whether the literal path p is clean (with a trailing
// slash): the real ServeMux rejects other paths, whose patterns can never
// match.
func clean(p string) bool {
	c := path.Clean(p)
	if strings.HasSuffix(p, "/") && c != "/" {
		c += "/"
	}
	return c == p
}

// Handle registers the handler for the given pattern.
func (mux *ServeMux) Handle(pattern string, handler Handler) {
	mux.register(pattern, handler)
}

// HandleFunc registers the handler function for the given pattern.
func (mux *ServeMux) HandleFunc(pattern string, handler func(ResponseWriter, *Request)) {
	if handler == nil {
		panic("http: nil handler")
	}
	mux.register(pattern, HandlerFunc(handler))
}

// Handle registers the handler for the given pattern in
// [DefaultServeMux].
func Handle(pattern string, handler Handler) {
	DefaultServeMux.register(pattern, handler)
}

// HandleFunc registers the handler function for the given pattern in
// [DefaultServeMux].
func HandleFunc(pattern string, handler func(ResponseWriter, *Request)) {
	if handler == nil {
		panic("http: nil handler")
	}
	DefaultServeMux.register(pattern, HandlerFunc(handler))
}

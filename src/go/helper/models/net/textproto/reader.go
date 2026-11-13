// Copyright 2010 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: the common headers as a map literal.

// Package textproto overrides initCommonHeader of the standard library's
// net/textproto (go1.27), whose source is the model otherwise: the map of
// common header keys is a literal rather than filled in a loop, which the
// first canonicalisation of a header key would have to unwind.
package textproto

func initCommonHeader() {
	commonHeader = map[string]string{
		"Accept":                    "Accept",
		"Accept-Charset":            "Accept-Charset",
		"Accept-Encoding":           "Accept-Encoding",
		"Accept-Language":           "Accept-Language",
		"Accept-Ranges":             "Accept-Ranges",
		"Cache-Control":             "Cache-Control",
		"Cc":                        "Cc",
		"Connection":                "Connection",
		"Content-Id":                "Content-Id",
		"Content-Language":          "Content-Language",
		"Content-Length":            "Content-Length",
		"Content-Transfer-Encoding": "Content-Transfer-Encoding",
		"Content-Type":              "Content-Type",
		"Cookie":                    "Cookie",
		"Date":                      "Date",
		"Dkim-Signature":            "Dkim-Signature",
		"Etag":                      "Etag",
		"Expires":                   "Expires",
		"From":                      "From",
		"Host":                      "Host",
		"If-Modified-Since":         "If-Modified-Since",
		"If-None-Match":             "If-None-Match",
		"In-Reply-To":               "In-Reply-To",
		"Last-Modified":             "Last-Modified",
		"Location":                  "Location",
		"Message-Id":                "Message-Id",
		"Mime-Version":              "Mime-Version",
		"Pragma":                    "Pragma",
		"Received":                  "Received",
		"Referer":                   "Referer",
		"Return-Path":               "Return-Path",
		"Server":                    "Server",
		"Set-Cookie":                "Set-Cookie",
		"Subject":                   "Subject",
		"To":                        "To",
		"User-Agent":                "User-Agent",
		"Via":                       "Via",
		"X-Forwarded-For":           "X-Forwarded-For",
		"X-Imforwards":              "X-Imforwards",
		"X-Powered-By":              "X-Powered-By",
	}
}

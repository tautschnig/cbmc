// Package net's addresses: IP, IPNet, and splitting host and port.
package main

import (
	"cprover"
	"net"
)

func main() {
	ip := net.ParseIP("192.168.1.2")
	cprover.Assert(ip != nil && ip.To4() != nil, "v4")
	cprover.Assert(ip.String() == "192.168.1.2", "string")
	_, n, err := net.ParseCIDR("10.0.0.0/8")
	cprover.Assert(err == nil && n.Contains(net.ParseIP("10.1.2.3")), "cidr")
	host, port, err := net.SplitHostPort("example.com:80")
	cprover.Assert(err == nil && host == "example.com" && port == "80", "split")
	cprover.Assert(net.JoinHostPort("::1", "80") == "[::1]:80", "join")
	_, _, err = net.SplitHostPort("nope")
	cprover.Assert(err != nil, "missing port")
	cprover.Assert(ip.Equal(net.IPv4(192, 168, 1, 3)), "should fail")
}

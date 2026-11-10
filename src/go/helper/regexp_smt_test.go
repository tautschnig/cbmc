package main

import "testing"

func TestRegLanSearch(t *testing.T) {
	for _, c := range []struct {
		pattern, want string
		ok            bool
	}{
		{`^[a-z]+[0-9]$`, `(re.++ (re.+ (re.range "a" "z")) (re.range "0" "9"))`, true},
		{`ab`, `(re.++ re.all (str.to_re "ab") re.all)`, true},
		{`(?i)k`, `(re.++ re.all (re.union (str.to_re "K") (str.to_re "k") (str.to_re "\u{212a}")) re.all)`, true},
		{`^a|b$`, `(re.union (re.++ (str.to_re "a") re.all) (re.++ re.all (str.to_re "b")))`, true},
		{`a\b`, ``, false},
		{`(?m)^a`, ``, false},
		{`a^b`, ``, false},
		{`"\\`, `(re.++ re.all (str.to_re """\u{5c}") re.all)`, true},
		{`é`, `(re.++ re.all (str.to_re "\u{e9}") re.all)`, true},
		{`^.$`, `(re.union (re.range "\u{0}" "\u{9}") (re.range "\u{b}" "\u{2fffe}") (str.to_re "\u{2ffff}"))`, true},
		{`^[^a]$`, `(re.union (re.range "\u{0}" "` + "`" + `") (re.range "b" "\u{2fffe}") (str.to_re "\u{2ffff}"))`, true},
		{`\x{30000}`, ``, false},
		{`[\x{2ffff}-\x{30000}]`, ``, false},
		{`^[\x{2ffff}-\x{10ffff}]$`, `(str.to_re "\u{2ffff}")`, true},
	} {
		got, ok := regLanSearch(c.pattern)
		if ok != c.ok || got != c.want {
			t.Errorf("%q: got %q %v, want %q %v", c.pattern, got, ok, c.want, c.ok)
		}
	}
}

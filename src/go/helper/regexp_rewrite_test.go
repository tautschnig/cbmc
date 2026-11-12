package main

import (
	"reflect"
	"regexp"
	"testing"
)

// nilZeroIntrinsics are the intrinsics whose methods return nil, rather
// than panic, for a nil receiver if n == 0; go_convertert::
// convert_regexp_dfa lowers a nil receiver accordingly.
var nilZeroIntrinsics = map[string]bool{
	"RegexpFindAllIndexDFA":  true,
	"RegexpFindAllStringDFA": true,
	"RegexpFindAllBytesDFA":  true,
	"RegexpSplitDFA":         true,
}

// TestNilReceiver checks, for every method that rewriteOf rewrites, when
// it panics for a nil receiver: always, except for those of
// nilZeroIntrinsics if n == 0.
func TestNilReceiver(t *testing.T) {
	methods := map[string]string{"MatchString": "RegexpMatchNFA",
		"Match": "RegexpMatchNFA", "ReplaceAllString": "RegexpReplaceAllDFA",
		"ReplaceAll": "RegexpReplaceAllBytesDFA"}
	for m, intrinsic := range findIntrinsics {
		methods[m] = intrinsic
	}
	for m, intrinsic := range taggedIntrinsics {
		methods[m] = intrinsic
	}
	var nilRegexp *regexp.Regexp
	for name, intrinsic := range methods {
		method := reflect.ValueOf(nilRegexp).MethodByName(name)
		if !method.IsValid() {
			t.Fatalf("no method %s", name)
		}
		for _, n := range []int{-1, 0, 1} {
			for _, subject := range []string{"", "ab"} {
				var args []reflect.Value
				hasN := false
				for i := 0; i < method.Type().NumIn(); i++ {
					in := method.Type().In(i)
					switch {
					case in.Kind() == reflect.String:
						args = append(args, reflect.ValueOf(subject))
					case in == reflect.TypeOf([]byte(nil)):
						args = append(args, reflect.ValueOf([]byte(subject)))
					case in.Kind() == reflect.Int:
						args = append(args, reflect.ValueOf(n))
						hasN = true
					case in.Kind() == reflect.Func:
						args = append(args, reflect.MakeFunc(in,
							func(a []reflect.Value) []reflect.Value { return a }))
					default:
						t.Fatalf("%s: parameter of type %s", name, in)
					}
				}
				panicked := func() (p bool) {
					defer func() { p = recover() != nil }()
					method.Call(args)
					return false
				}()
				want := !(hasN && n == 0 && nilZeroIntrinsics[intrinsic])
				if panicked != want {
					t.Errorf("%s(%q, n=%d) on nil: panics %v, the converter %v",
						name, subject, n, panicked, want)
				}
			}
		}
	}
}

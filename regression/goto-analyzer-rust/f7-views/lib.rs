// Searches of the Vec that the loop grows, through Deref (contains) and an
// iterator (position): F7. A HashSet and push_str: not reported.
use std::collections::HashSet;

pub fn slow_dedup_contains(xs: &[u32]) -> Vec<u32> {
    let mut out = Vec::new();
    for &x in xs {
        if !out.contains(&x) {
            out.push(x);
        }
    }
    out
}

pub fn slow_dedup_position(xs: &[u32]) -> Vec<u32> {
    let mut out: Vec<u32> = Vec::new();
    for &x in xs {
        if out.iter().position(|y| *y == x).is_none() {
            out.push(x);
        }
    }
    out
}

pub fn fast_dedup_set(xs: &[u32]) -> Vec<u32> {
    let mut seen = HashSet::new();
    let mut out = Vec::new();
    for &x in xs {
        if seen.insert(x) {
            out.push(x);
        }
    }
    out
}

pub fn fast_concat(parts: &[&str]) -> String {
    let mut s = String::new();
    for p in parts {
        s.push_str(p);
    }
    s
}

// A collection created anew in each iteration (globset's tokens_to_regex):
// the walk sees only what this iteration added.
pub fn fast_fresh_parts(groups: &[Vec<u32>]) -> usize {
    let mut total = 0;
    for g in groups {
        let mut parts = Vec::new();
        for &x in g {
            parts.push(x);
        }
        if parts.contains(&7) {
            total += 1;
        }
    }
    total
}

// UTF-8 validation of the whole buffer per byte (std::str::from_utf8 walks
// its slice).
pub fn slow_validate_each(bytes: &[u8]) -> Vec<u8> {
    let mut out = Vec::new();
    for &b in bytes {
        if std::str::from_utf8(&out).is_ok() {
            out.push(b);
        }
    }
    out
}

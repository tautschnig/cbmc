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

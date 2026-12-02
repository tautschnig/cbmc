// An index loop over the Vec that the outer loop pushes to: F7 (nested
// loops). The same inner loop over a Vec that does not grow: not F7.
pub fn slow_dedup_index(xs: &[u32]) -> Vec<u32> {
    let mut out: Vec<u32> = Vec::new();
    let mut i = 0;
    while i < xs.len() {
        let mut found = false;
        let mut j = 0;
        while j < out.len() {
            if out[j] == xs[i] {
                found = true;
                break;
            }
            j += 1;
        }
        if !found {
            out.push(xs[i]);
        }
        i += 1;
    }
    out
}

pub fn fast_sums(xs: &[u32], v: &Vec<u32>) -> u64 {
    let mut total = 0u64;
    let mut i = 0;
    while i < xs.len() {
        let mut j = 0;
        while j < v.len() {
            total += (v[j] ^ xs[i]) as u64;
            j += 1;
        }
        i += 1;
    }
    total
}

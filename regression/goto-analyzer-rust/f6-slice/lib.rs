// A search per iteration of a slice that the loop does not change: F6.
// With a HashSet: not reported.
use std::collections::HashSet;

pub fn slow_count_known(items: &[u32], known: &[u32]) -> usize {
    let mut n = 0;
    for x in items {
        if known.contains(x) {
            n += 1;
        }
    }
    n
}

pub fn fast_count_known(items: &[u32], known: &HashSet<u32>) -> usize {
    let mut n = 0;
    for x in items {
        if known.contains(x) {
            n += 1;
        }
    }
    n
}

// The calls of Rust std operations that the std table describes are
// reported as such in the callee report and the statistics.
pub fn dedup(xs: &[u32]) -> Vec<u32> {
    let mut out = Vec::new();
    for &x in xs {
        if !out.contains(&x) {
            out.insert(0, x);
        }
    }
    out
}

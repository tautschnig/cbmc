// Vec::insert walks (shifts) and grows the Vec: F7 for insertion at the
// front and for sorted insertion. push: not reported.
pub fn slow_insert_front(xs: &[u32]) -> Vec<u32> {
    let mut out = Vec::new();
    for &x in xs {
        out.insert(0, x);
    }
    out
}

pub fn slow_sorted_insert(xs: &[u32]) -> Vec<u32> {
    let mut out: Vec<u32> = Vec::new();
    for &x in xs {
        let at = match out.binary_search(&x) {
            Ok(i) => i,
            Err(i) => i,
        };
        out.insert(at, x);
    }
    out
}

pub fn fast_push(xs: &[u32]) -> Vec<u32> {
    let mut out = Vec::new();
    for &x in xs {
        out.push(x);
    }
    out
}

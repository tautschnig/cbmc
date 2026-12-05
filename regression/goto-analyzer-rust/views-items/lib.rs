// The item of a loop over a string's segments is a new slice in each
// iteration (semver's Prerelease::cmp): a walk of it is not a walk of a
// collection that stays the same, so neither F2 nor F6. A search of the
// whole string per segment is (F2).
pub fn count_numeric(s: &str) -> usize {
    let mut n = 0;
    for segment in s.split('.') {
        if segment.bytes().all(|b| b.is_ascii_digit()) {
            n += 1;
        }
    }
    n
}

pub fn count_with_rescan(s: &str) -> usize {
    let mut n = 0;
    for segment in s.split('.') {
        if s.bytes().all(|b| b != b'#') {
            n += segment.len();
        }
    }
    n
}

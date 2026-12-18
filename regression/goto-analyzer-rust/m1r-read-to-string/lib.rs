use std::fs;

// The whole file, then its lines in one pass.
pub fn count_words(path: &str) -> usize {
    let text = fs::read_to_string(path).unwrap();
    let mut words = 0;
    for line in text.lines() {
        words += line.len();
    }
    words
}

// The lines are kept and sorted.
pub fn sorted(path: &str) -> usize {
    let text = fs::read_to_string(path).unwrap();
    let mut lines: Vec<&str> = text.lines().collect();
    lines.sort();
    lines.len()
}

// A configuration file at a constant path.
pub fn settings() -> usize {
    let text = fs::read_to_string("/etc/example.conf").unwrap();
    let mut keys = 0;
    for line in text.lines() {
        if line.contains('=') {
            keys += 1;
        }
    }
    keys
}

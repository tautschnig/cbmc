// Kani's names of local items omit the crate, so the module `http` here
// gives `http::HeaderMap::append` the name that http's HeaderMap::append
// (re-exported as `http::HeaderMap`) has in the model of a crate that
// uses http. The std table makes HeaderMap's operations constant time
// (a hash table, although the body is a loop); another type of the same
// name keeps the summary of its body.
pub mod http {
    pub struct HeaderMap {
        entries: Vec<(u64, u64)>,
    }

    impl HeaderMap {
        pub fn new() -> Self {
            HeaderMap { entries: Vec::new() }
        }

        pub fn append(&mut self, key: u64, value: u64) -> bool {
            for e in self.entries.iter_mut() {
                if e.0 == key {
                    e.1 = value;
                    return true;
                }
            }
            self.entries.push((key, value));
            false
        }
    }
}

pub mod other {
    pub struct HeaderMap {
        entries: Vec<(u64, u64)>,
    }

    impl HeaderMap {
        pub fn new() -> Self {
            HeaderMap { entries: Vec::new() }
        }

        pub fn append(&mut self, key: u64, value: u64) -> bool {
            for e in self.entries.iter_mut() {
                if e.0 == key {
                    e.1 = value;
                    return true;
                }
            }
            self.entries.push((key, value));
            false
        }
    }
}

pub fn fill_headers(map: &mut http::HeaderMap, keys: &[u64]) {
    for &k in keys {
        map.append(k, 1);
    }
}

pub fn fill_other(map: &mut other::HeaderMap, keys: &[u64]) {
    for &k in keys {
        map.append(k, 1);
    }
}

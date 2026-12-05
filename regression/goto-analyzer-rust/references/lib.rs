// Two reference parameters, one of them `&mut`, do not alias (url's
// parse_path writes `*has_host` in the loop that edits the serialization).
// With a Kani that records the kind of reference of each parameter
// (`#rust_reference`), the write through `has_host` cannot change
// `self.out`; without it, or through a raw pointer, the write may change
// the length (its address is taken in std's extend code, which
// Vec::extend of a TrustedLen iterator reaches), and the candidate is
// dropped.
pub struct Parser {
    out: Vec<u8>,
}

impl Parser {
    fn shorten(&mut self, start: usize) {
        if let Some(i) = self.out[start..].iter().rposition(|b| *b == b'/') {
            self.out.truncate(start + i);
        }
    }

    pub fn path(&mut self, input: &str, start: usize, has_host: &mut bool) {
        for c in input.split('/') {
            if c == ".." {
                self.shorten(start);
                *has_host = false;
            } else {
                self.out.extend(c.bytes());
            }
        }
    }

    pub fn path_raw(&mut self, input: &str, start: usize, has_host: *mut bool) {
        for c in input.split('/') {
            if c == ".." {
                self.shorten(start);
                unsafe {
                    *has_host = false;
                }
            } else {
                self.out.extend(c.bytes());
            }
        }
    }
}

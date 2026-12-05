// url's path parser (url-1187): each `..` truncates the serialization to a
// slash and searches it backwards from its end; the scheme and host before
// the path stay. Each iteration costs O(serialization) whether or not the
// serialization grows: an edit in place (F7, low confidence). A truncation
// is a decrease to a kept prefix, not a reset; `clear` is a reset.
pub struct Serializer {
    out: String,
}

impl Serializer {
    fn shorten(&mut self, start: usize) {
        if let Some(i) = self.out[start..].rfind('/') {
            self.out.truncate(start + i);
        }
    }

    pub fn path(&mut self, input: &str, start: usize) {
        for c in input.chars() {
            if c == '.' {
                self.shorten(start);
            } else {
                self.out.push(c);
            }
        }
    }

    fn restart(&mut self) {
        if self.out.rfind('/').is_some() {
            self.out.clear();
        }
    }

    pub fn path_reset(&mut self, input: &str) {
        for c in input.chars() {
            if c == '.' {
                self.restart();
            } else {
                self.out.push(c);
            }
        }
    }
}

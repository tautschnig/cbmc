// Searches from a cursor to the end of the input, repeated while the
// cursor moves by less than the search covers: F2 (tail rescan). Scans
// that advance the cursor to where the search stopped are linear.
pub struct Parser<'a> {
    src: &'a str,
    pos: usize,
}

impl<'a> Parser<'a> {
    pub fn new(src: &'a str) -> Self {
        Parser { src, pos: 0 }
    }

    fn rest(&self) -> &'a str {
        &self.src[self.pos..]
    }

    fn advance(&mut self, n: usize) {
        self.pos += n;
    }

    // ron's escaped_byte_buf before the fix: the closing quote is searched
    // from the cursor again after every escape.
    pub fn slow_escapes(&mut self) -> usize {
        let mut escapes = 0;
        loop {
            let end = match self.rest().find('"') {
                Some(end) => end,
                None => return escapes,
            };
            match self.rest()[..end].find('\\') {
                Some(escape) => {
                    escapes += 1;
                    self.advance(escape + 2);
                }
                None => {
                    self.advance(end + 1);
                    return escapes;
                }
            }
        }
    }

    // ron's next_bytes_is_float before the fix: a search of the rest of the
    // input for every number; the loop is in the caller.
    fn number_has_range(&self) -> bool {
        self.rest().find("..").is_some()
    }

    pub fn slow_numbers(&mut self) -> usize {
        let mut ranges = 0;
        while self.pos < self.src.len() {
            if self.number_has_range() {
                ranges += 1;
            }
            self.advance(1);
        }
        ranges
    }

    // Linear: the cursor moves to where the search stopped.
    pub fn fast_lines(&mut self) -> usize {
        let mut lines = 0;
        while let Some(end) = self.rest().find('\n') {
            lines += 1;
            self.advance(end + 1);
        }
        lines
    }

    // Linear: a search of a window bounded by the next delimiter.
    pub fn fast_window(&mut self, end: usize) -> usize {
        let mut n = 0;
        while self.pos < end {
            if self.src[self.pos..end].find(',').is_some() {
                n += 1;
            }
            self.advance(1);
        }
        n
    }

    // Linear: the cursor advances by a callee's search result.
    fn next_word(&self) -> usize {
        self.rest().find(' ').unwrap_or(self.rest().len())
    }

    pub fn fast_words(&mut self) -> usize {
        let mut words = 0;
        while self.pos < self.src.len() {
            let n = self.next_word();
            words += 1;
            self.advance(n + 1);
        }
        words
    }
}

// A local cursor: each line searches the rest of the text for a marker.
pub fn slow_local_cursor(text: &str) -> usize {
    let mut pos = 0;
    let mut hits = 0;
    while pos < text.len() {
        if text[pos..].contains("END") {
            hits += 1;
        }
        pos += 1;
    }
    hits
}

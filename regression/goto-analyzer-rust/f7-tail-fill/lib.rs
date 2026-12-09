// A resize that fills only the new tail (arrow's MutableBuffer::resize):
// it writes `new_len - len` bytes and then sets `len = new_len`, so its
// cost is the cost of what it adds, not linear in the length.
pub struct Buffer {
    data: Vec<u8>,
    len: usize,
}

impl Buffer {
    fn resize(&mut self, new_len: usize, value: u8) {
        if new_len > self.len {
            let diff = new_len - self.len;
            self.data.reserve(diff);
            unsafe {
                self.data.as_mut_ptr().add(self.len).write_bytes(value, diff);
            }
        }
        self.len = new_len;
    }

    // Rewrites the whole buffer: linear in the new length.
    fn refill(&mut self, new_len: usize, value: u8) {
        self.data.reserve(new_len);
        unsafe {
            self.data.as_mut_ptr().write_bytes(value, new_len);
        }
        self.len = new_len;
    }
}

pub fn ceil(value: usize, divisor: usize) -> usize {
    value.div_ceil(divisor)
}

// arrow's BooleanBufferBuilder: a bit length and a byte buffer.
pub struct Bits {
    buffer: Buffer,
    len: usize,
}

impl Bits {
    pub fn append_n(&mut self, additional: usize) {
        let new_len = self.len + additional;
        self.buffer.resize(ceil(new_len, 8), 0xFF);
        self.len = new_len;
    }

    pub fn append_n_refill(&mut self, additional: usize) {
        let new_len = self.len + additional;
        self.buffer.refill(ceil(new_len, 8), 0xFF);
        self.len = new_len;
    }
}

pub fn bits(b: &mut Bits, xs: &[usize]) {
    for x in xs {
        b.append_n(*x);
    }
}

pub fn bits_refill(b: &mut Bits, xs: &[usize]) {
    for x in xs {
        b.append_n_refill(*x);
    }
}

// Growth by doubling written by hand (oxc's MultiIndexVec): `push` calls
// `grow_to` only when the length reaches the capacity, and `grow_to` copies
// the old items and doubles the capacity with checked arithmetic and
// conversions. The copy is amortised over the pushes.
use std::alloc::{alloc, Layout};
use std::ptr::NonNull;

pub struct Table {
    data: NonNull<u64>,
    len: u32,
    cap: u32,
}

impl Table {
    fn grow_to(&mut self, min_cap: usize) {
        let max_len = u32::MAX as usize;
        let new_cap = if self.cap == 0 {
            min_cap.max(4)
        } else {
            (self.cap as usize)
                .checked_mul(2)
                .expect("capacity overflow")
                .max(min_cap)
        }
        .min(max_len);
        let old_len = self.len as usize;
        unsafe {
            let layout = Layout::array::<u64>(new_cap).unwrap();
            let data = alloc(layout) as *mut u64;
            if self.cap > 0 {
                std::ptr::copy_nonoverlapping(self.data.as_ptr(), data, old_len);
            }
            self.data = NonNull::new_unchecked(data);
            self.cap = u32::try_from(new_cap).expect("capacity exceeds u32");
        }
    }

    pub fn push(&mut self, x: u64) {
        if self.len == self.cap {
            self.grow_to(self.len as usize + 1);
        }
        unsafe {
            self.data.as_ptr().add(self.len as usize).write(x);
        }
        self.len += 1;
    }
}

pub fn table(xs: &[u64]) -> usize {
    let mut t = Table {
        data: NonNull::dangling(),
        len: 0,
        cap: 0,
    };
    for x in xs {
        t.push(*x);
    }
    t.len as usize
}

// The same with growth by a constant number of items: each 16th push
// copies all items, O(n^2) for n pushes.
pub struct Slow {
    data: NonNull<u64>,
    len: u32,
    cap: u32,
}

impl Slow {
    fn grow_to(&mut self, min_cap: usize) {
        let new_cap = (self.cap as usize)
            .checked_add(16)
            .expect("capacity overflow")
            .max(min_cap);
        let old_len = self.len as usize;
        unsafe {
            let layout = Layout::array::<u64>(new_cap).unwrap();
            let data = alloc(layout) as *mut u64;
            if self.cap > 0 {
                std::ptr::copy_nonoverlapping(self.data.as_ptr(), data, old_len);
            }
            self.data = NonNull::new_unchecked(data);
            self.cap = u32::try_from(new_cap).expect("capacity exceeds u32");
        }
    }

    pub fn push(&mut self, x: u64) {
        if self.len == self.cap {
            self.grow_to(self.len as usize + 1);
        }
        unsafe {
            self.data.as_ptr().add(self.len as usize).write(x);
        }
        self.len += 1;
    }
}

pub fn slow(xs: &[u64]) -> usize {
    let mut t = Slow {
        data: NonNull::dangling(),
        len: 0,
        cap: 0,
    };
    for x in xs {
        t.push(*x);
    }
    t.len as usize
}

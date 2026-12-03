use std::io::Read;

pub struct Groups {
    groups: Vec<(usize, usize)>,
    limit: usize,
}

impl Groups {
    // A view accessor: returns an iterator of a parameter's collection.
    fn small_groups(&self) -> impl Iterator<Item = (usize, usize)> + '_ {
        self.groups
            .iter()
            .filter(move |g| g.1 - g.0 <= self.limit)
            .cloned()
    }

    // Each call walks all groups (collect of the view) and adds one.
    fn clone_one(&mut self) {
        let candidates: Vec<_> = self.small_groups().collect();
        let g = candidates[0];
        self.groups.push(g);
    }

    pub fn slow_clone_groups(&mut self, n: usize) {
        for _ in 0..n {
            self.clone_one();
        }
    }

    // A search of a suffix from a parameter, while the loop grows the
    // collection.
    fn exists(&self, start: usize, x: usize) -> bool {
        self.groups[start..].iter().any(|g| g.0 == x)
    }

    pub fn slow_inherit(&mut self, start: usize, parent: &[(usize, usize)]) {
        for p in parent {
            if !self.exists(start, p.0) {
                self.groups.push(*p);
            }
        }
    }
}

// A search of another collection in a closure, once per item (F6).
pub fn slow_indices(table: &[u32], names: Vec<u32>) -> Vec<Option<usize>> {
    names
        .into_iter()
        .map(|n| table.iter().position(|t| *t == n))
        .collect()
}

// Constant work in the closure: no finding.
pub fn fast_total(names: &[String]) -> usize {
    names.iter().map(|n| n.len() + 1).sum()
}

// The callback walks the buffer that the reading loop grows, through
// `&mut dyn FnMut` (cargo-util's read2 before its fix).
fn read_all(mut input: &[u8], data: &mut dyn FnMut(&mut Vec<u8>, bool)) {
    let mut buffer = Vec::new();
    let mut done = false;
    loop {
        if !done && input.read_to_end(&mut buffer).is_ok() {
            done = true;
        }
        data(&mut buffer, done);
        if done {
            break;
        }
    }
}

pub fn slow_lines(input: &[u8]) -> usize {
    let mut lines = 0;
    read_all(input, &mut |data, eof| {
        let end = if eof {
            data.len()
        } else {
            match data.iter().rposition(|b| *b == b'\n') {
                Some(i) => i + 1,
                None => return,
            }
        };
        lines += 1;
        data.drain(..end);
    });
    lines
}

pub struct Stack {
    items: Vec<u32>,
}

impl Stack {
    // A `for` loop over a view: linear in `self.items.len()` (its summary),
    // so that the caller's loop, which grows the stack, is reported.
    fn in_scope(&self, x: u32) -> bool {
        for item in self.items.iter().rev() {
            if *item == x {
                return true;
            }
        }
        false
    }

    pub fn slow_push_new(&mut self, xs: &[u32]) {
        for x in xs {
            if !self.in_scope(*x) {
                self.items.push(*x);
            }
        }
    }
}

// A collection in a RefCell (html5ever's open elements): the borrows are
// views of the cell's value, and a push through `borrow_mut()` grows it.
pub struct Builder {
    open: std::cell::RefCell<Vec<u32>>,
}

impl Builder {
    fn open_contains(&self, x: u32) -> bool {
        for e in self.open.borrow().iter().rev() {
            if *e == x {
                return true;
            }
        }
        false
    }

    pub fn slow_open_all(&self, xs: &[u32]) {
        for x in xs {
            if !self.open_contains(*x) {
                self.open.borrow_mut().push(*x);
            }
        }
    }
}

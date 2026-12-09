// A walk that runs once per collection (arrow's NullBufferBuilder
// materialising its bitmap): it runs only while an Option is None
// (`is_none()`, `!is_some()`), and the same path sets it to Some, so later
// calls skip it.
pub struct Lazy {
    items: Vec<u32>,
    index: Option<Vec<u32>>,
}

impl Lazy {
    fn build_index(&mut self) {
        if self.index.is_none() {
            let mut v = Vec::new();
            let mut i = 0;
            while i < self.items.len() {
                v.push(self.items[i]);
                i += 1;
            }
            self.index = Some(v);
        }
    }

    pub fn push(&mut self, x: u32) {
        self.build_index();
        self.items.push(x);
        if let Some(ix) = self.index.as_mut() {
            ix.push(x);
        }
    }
}

pub fn lazy(xs: &[u32]) -> usize {
    let mut l = Lazy {
        items: Vec::new(),
        index: None,
    };
    for x in xs {
        l.push(*x);
    }
    l.items.len()
}

// `!is_some()`, and the walk in a callee on the one-time path.
pub struct Cached {
    items: Vec<u32>,
    max: Option<u32>,
}

impl Cached {
    fn scan(&self) -> u32 {
        let mut m = 0;
        let mut i = 0;
        while i < self.items.len() {
            m = m.max(self.items[i]);
            i += 1;
        }
        m
    }

    fn max(&mut self) -> u32 {
        if !self.max.is_some() {
            let m = self.scan();
            self.max = Some(m);
        }
        self.max.unwrap()
    }

    pub fn push(&mut self, x: u32) -> u32 {
        let m = self.max();
        self.items.push(x);
        m
    }
}

pub fn cached(xs: &[u32]) -> u32 {
    let mut c = Cached {
        items: Vec::new(),
        max: None,
    };
    let mut m = 0;
    for x in xs {
        m = c.push(*x);
    }
    m
}

// The same test, but the path does not set the Option: the walk runs on
// every call.
pub struct Eager {
    items: Vec<u32>,
    index: Option<Vec<u32>>,
    sum: u64,
}

impl Eager {
    fn total(&mut self) {
        if self.index.is_none() {
            let mut s = 0u64;
            let mut i = 0;
            while i < self.items.len() {
                s += self.items[i] as u64;
                i += 1;
            }
            self.sum = s;
        }
    }

    pub fn push(&mut self, x: u32) {
        self.total();
        self.items.push(x);
    }
}

pub fn eager(xs: &[u32]) -> usize {
    let mut e = Eager {
        items: Vec::new(),
        index: None,
        sum: 0,
    };
    for x in xs {
        e.push(*x);
    }
    e.items.len()
}

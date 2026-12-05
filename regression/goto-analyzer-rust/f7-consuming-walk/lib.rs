// Consuming walks: a callee that walks a collection and empties it (a
// `drain(..)`, a walk followed by a `clear`) costs O(n) once per n
// growths, so a loop that calls it and grows the collection on other paths
// is linear.
use std::collections::BinaryHeap;

pub enum Token {
    Push(u32),
    Flush,
}

// proc_macro2's DeferredTokenStream: tokens are batched in `extra` and
// moved to `stream` in one `drain(..)`.
pub struct Deferred {
    stream: Vec<u32>,
    extra: Vec<u32>,
}

impl Deferred {
    fn evaluate_now(&mut self) {
        if !self.extra.is_empty() {
            self.stream.extend(self.extra.drain(..));
        }
    }

    fn step(&mut self, token: &Token) {
        match token {
            Token::Push(t) => self.extra.push(*t),
            Token::Flush => self.evaluate_now(),
        }
    }
}

pub fn deferred(tokens: &[Token]) -> usize {
    let mut d = Deferred {
        stream: Vec::new(),
        extra: Vec::new(),
    };
    for token in tokens {
        d.step(token);
    }
    d.stream.len()
}

// quinn's PendingStreamsQueue::clear: BinaryHeap::clear.
pub struct Queue {
    heap: BinaryHeap<u64>,
}

impl Queue {
    fn step(&mut self, token: &Token) {
        match token {
            Token::Push(t) => self.heap.push(*t as u64),
            Token::Flush => self.heap.clear(),
        }
    }
}

pub fn queue(tokens: &[Token]) -> usize {
    let mut q = Queue {
        heap: BinaryHeap::new(),
    };
    for token in tokens {
        q.step(token);
    }
    q.heap.len()
}

// A walk followed by a reset in the same call (decode once, then clear).
pub struct Section {
    buf: Vec<u8>,
    sum: u64,
}

impl Section {
    fn line(&mut self, l: &[u8]) {
        if l.is_empty() {
            for b in self.buf.iter() {
                self.sum += *b as u64;
            }
            self.buf.clear();
        } else {
            self.buf.push(l[0]);
        }
    }
}

pub fn section(lines: &[&[u8]]) -> u64 {
    let mut s = Section {
        buf: Vec::new(),
        sum: 0,
    };
    for l in lines {
        s.line(l);
    }
    s.sum
}

// Not consuming: a walk and a growth, and the clear only on another path.
pub struct Scan {
    buf: Vec<u8>,
    hits: u64,
}

impl Scan {
    fn line(&mut self, l: &[u8]) {
        if l.is_empty() {
            self.buf.clear();
        } else {
            if self.buf.contains(&l[0]) {
                self.hits += 1;
            }
            self.buf.push(l[0]);
        }
    }
}

pub fn scan(lines: &[&[u8]]) -> u64 {
    let mut s = Scan {
        buf: Vec::new(),
        hits: 0,
    };
    for l in lines {
        s.line(l);
    }
    s.hits
}

// A recursive printer (syn's printing functions call each other) that
// appends to the batching stream: the walk is the drain(..) in
// evaluate_now, reached through the recursion.
pub enum Tree {
    Leaf(u32),
    Node(Vec<Tree>),
}

fn print_tree(t: &Tree, out: &mut Deferred) {
    match t {
        Tree::Leaf(x) => out.step(&Token::Push(*x)),
        Tree::Node(children) => {
            out.evaluate_now();
            for c in children {
                print_tree(c, out);
            }
        }
    }
}

pub fn print_all(ts: &[Tree]) -> usize {
    let mut d = Deferred {
        stream: Vec::new(),
        extra: Vec::new(),
    };
    for t in ts {
        print_tree(t, &mut d);
    }
    d.stream.len()
}

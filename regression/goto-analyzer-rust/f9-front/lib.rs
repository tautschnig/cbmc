// Removal at the front in a loop: F9. VecDeque::pop_front, removal at the
// back and pop: not reported.
use std::collections::VecDeque;

pub fn slow_remove_front(mut v: Vec<u32>) -> u64 {
    let mut sum = 0u64;
    while !v.is_empty() {
        sum += v.remove(0) as u64;
    }
    sum
}

pub fn slow_drain_front(mut v: Vec<u32>) -> u64 {
    let mut sum = 0u64;
    while !v.is_empty() {
        for x in v.drain(..1) {
            sum += x as u64;
        }
    }
    sum
}

pub fn slow_string_remove_front(mut s: String) -> usize {
    let mut n = 0;
    while !s.is_empty() {
        s.remove(0);
        n += 1;
    }
    n
}

pub fn fast_queue(mut q: VecDeque<u32>) -> u64 {
    let mut sum = 0u64;
    while let Some(x) = q.pop_front() {
        sum += x as u64;
    }
    sum
}

pub fn fast_remove_back(mut v: Vec<u32>) -> u64 {
    let mut sum = 0u64;
    while !v.is_empty() {
        let last = v.len() - 1;
        sum += v.remove(last) as u64;
    }
    sum
}

pub fn fast_pop(mut v: Vec<u32>) -> u64 {
    let mut sum = 0u64;
    while let Some(x) = v.pop() {
        sum += x as u64;
    }
    sum
}

// A collection created anew in each iteration (matchit's denormalize_params):
// the front insertion moves only this iteration's few items.
pub fn fast_fresh_front(items: &[Vec<u8>]) -> usize {
    let mut n = 0;
    for item in items {
        let mut next = item.clone();
        next.insert(0, b'{');
        n += next.len();
    }
    n
}

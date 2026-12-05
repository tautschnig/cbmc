// Kani 0.68 sets the discriminant of an uninhabited variant (here
// `E::V0(Never)` in `make::<Empty>`, code that cannot run) to an unwrapped
// niche value: 0x100000000 in the 8-bit tag of `E`. The lowering of Rust
// models wraps such constants around their type, as rustc does; before,
// goto-analyzer aborted on them (invariant in bvrep2integer).
pub enum Never {}

pub enum E<P> {
    V0(P),
    V1(bool),
    V2,
    V3,
}

pub trait Source {
    type Item;
    fn get(&self) -> Result<Self::Item, u8>;
}

fn make<S: Source>(s: &S) -> Result<E<S::Item>, u8> {
    let p = s.get()?;
    Ok(E::V0(p))
}

pub struct Empty;

impl Source for Empty {
    type Item = Never;
    fn get(&self) -> Result<Never, u8> {
        Err(1)
    }
}

pub fn make_empty(s: &Empty) -> bool {
    make(s).is_ok()
}

pub fn dedup(xs: &[u32]) -> Vec<u32> {
    let mut out = Vec::new();
    for &x in xs {
        if !out.contains(&x) {
            out.push(x);
        }
    }
    out
}

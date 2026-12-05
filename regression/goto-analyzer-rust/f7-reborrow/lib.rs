// A collection reached through a reference that is bound once before the
// loop (`if let Some(body) = &mut f.body`, swc's object-rest lowering):
// `&mut body.stmts` is a new temporary in each iteration, but the address
// is the same, so the insertions at the front are F7. A reference that the
// loop binds anew (an iterator over several blocks) is not.
pub struct Block {
    stmts: Vec<u32>,
}

pub struct Function {
    body: Option<Block>,
}

pub fn prepend(f: &mut Function, new: Vec<u32>) {
    if let Some(body) = &mut f.body {
        for s in new.into_iter().rev() {
            body.stmts.insert(0, s);
        }
    }
}

pub fn prepend_each(blocks: &mut [Block], x: u32) {
    for b in blocks.iter_mut() {
        b.stmts.insert(0, x);
    }
}

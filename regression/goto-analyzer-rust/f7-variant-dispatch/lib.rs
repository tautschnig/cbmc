// A dispatcher that handles every event with one `match` (roxmltree's
// Context::token): only the arm of the variant passed walks and grows the
// collection. Calls with a constant variant use the summary of that arm.
pub enum Event {
    Comment(u32),
    Start(u32),
    Text(u32),
}

pub struct Ctx {
    names: Vec<u32>,
    comments: u64,
    text: u64,
}

impl Ctx {
    pub fn event(&mut self, event: Event) {
        match event {
            Event::Comment(n) => self.comments += n as u64,
            Event::Start(name) => {
                if !self.names.contains(&name) {
                    self.names.push(name);
                }
            }
            Event::Text(n) => self.text += n as u64,
        }
    }
}

pub fn slow_starts(ctx: &mut Ctx, items: &[u32]) {
    for &x in items {
        ctx.event(Event::Start(x));
    }
}

pub fn fast_comments(ctx: &mut Ctx, items: &[u32]) {
    for &x in items {
        ctx.event(Event::Comment(x));
    }
}

pub fn fast_text(ctx: &mut Ctx, items: &[u32]) {
    for &x in items {
        ctx.event(Event::Text(x));
    }
}

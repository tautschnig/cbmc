// A parser that pushes on an open token and pops on a close token
// (html5ever's open-element stack): the stack grows in net on inputs of
// open tokens, so a search of the stack per token is quadratic (F7). A
// step that pushes and pops in the same call does not grow the stack.
pub enum Token {
    Open(u32),
    Close,
    Text,
}

pub struct Parser {
    stack: Vec<u32>,
    depth_errors: usize,
}

impl Parser {
    fn in_scope(&self, name: u32) -> bool {
        self.stack.iter().any(|x| *x == name)
    }

    fn step(&mut self, token: &Token) {
        match token {
            Token::Open(name) => {
                if self.in_scope(*name) {
                    self.depth_errors += 1;
                }
                self.stack.push(*name);
            }
            Token::Close => {
                self.stack.pop();
            }
            Token::Text => {}
        }
    }

    // Push, search, pop: the size is the same after every call.
    fn balanced_step(&mut self, token: &Token) {
        if let Token::Open(name) = token {
            self.stack.push(*name);
            if self.in_scope(name + 1) {
                self.depth_errors += 1;
            }
            self.stack.pop();
        }
    }
}

pub fn parse(tokens: &[Token]) -> usize {
    let mut parser = Parser {
        stack: Vec::new(),
        depth_errors: 0,
    };
    for token in tokens {
        parser.step(token);
    }
    parser.depth_errors
}

pub fn parse_balanced(tokens: &[Token]) -> usize {
    let mut parser = Parser {
        stack: Vec::new(),
        depth_errors: 0,
    };
    for token in tokens {
        parser.balanced_step(token);
    }
    parser.depth_errors
}

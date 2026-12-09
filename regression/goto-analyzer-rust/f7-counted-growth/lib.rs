// A loop that counts from the size of a collection up to a bound and
// grows the collection by one item per iteration (parcel_sourcemap's
// SourceMap::ensure_lines) runs as many times as it adds: its cost is the
// growth, not a cost linear in the bound per call.
pub struct Line {
    columns: Vec<u32>,
}

pub struct Map {
    lines: Vec<Line>,
}

impl Map {
    fn ensure_lines(&mut self, generated_line: usize) {
        let mut line = self.lines.len();
        if line <= generated_line {
            self.lines.reserve(generated_line - self.lines.len() + 1);
            while line <= generated_line {
                self.lines.push(Line { columns: Vec::new() });
                line += 1;
            }
        }
    }

    // Counts from 0 instead: it adds generated_line + 1 lines on every call.
    fn append_lines(&mut self, generated_line: usize) {
        let mut line = 0;
        while line <= generated_line {
            self.lines.push(Line { columns: Vec::new() });
            line += 1;
        }
    }

    // Counts down from the size: it doubles the lines on every call.
    pub fn double_lines(&mut self) {
        let mut line = self.lines.len();
        while line > 0 {
            self.lines.push(Line { columns: Vec::new() });
            line -= 1;
        }
    }

    pub fn add_mapping(&mut self, generated_line: usize, column: u32) {
        self.ensure_lines(generated_line);
        self.lines[generated_line].columns.push(column);
    }

    pub fn add_mapping_appending(&mut self, generated_line: usize, column: u32) {
        self.append_lines(generated_line);
        self.lines[generated_line].columns.push(column);
    }
}

// lightningcss' printer: a line counter that grows with the output, and a
// source map entry for each item written.
pub struct Printer {
    map: Map,
    line: usize,
}

impl Printer {
    pub fn newline(&mut self) {
        self.line += 1;
    }

    pub fn write(&mut self, column: u32) {
        self.map.add_mapping(self.line, column);
    }

    pub fn write_appending(&mut self, column: u32) {
        self.map.add_mapping_appending(self.line, column);
    }
}

pub fn print(p: &mut Printer, columns: &[u32]) {
    for c in columns {
        p.write(*c);
        p.newline();
    }
}

pub fn print_appending(p: &mut Printer, columns: &[u32]) {
    for c in columns {
        p.write_appending(*c);
        p.newline();
    }
}

pub fn print_doubling(p: &mut Printer, columns: &[u32]) {
    for c in columns {
        p.map.double_lines();
        p.write(*c);
    }
}

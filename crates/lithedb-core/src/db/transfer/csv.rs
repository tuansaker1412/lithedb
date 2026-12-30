use std::io::{BufRead, ErrorKind};

/// Stops a file with a missing quote from being read into memory as one value.
const MAX_RECORD: usize = 64 * 1024 * 1024;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Field {
    pub text: String,
    /// Tells an empty string (`""`) from a missing value.
    pub quoted: bool,
}

/// Reads CSV with quoted values that may contain delimiters, quotes and line breaks.
pub struct CsvReader<R> {
    reader: R,
    delimiter: u8,
    lines_read: u64,
    /// The line on which the last record started.
    line: u64,
}

impl<R: BufRead> CsvReader<R> {
    pub fn new(mut reader: R, delimiter: u8) -> Result<Self, String> {
        let start = reader.fill_buf().map_err(|e| e.to_string())?;
        if start.starts_with(b"\xef\xbb\xbf") {
            reader.consume(3);
        }
        Ok(Self {
            reader,
            delimiter,
            lines_read: 0,
            line: 0,
        })
    }

    pub fn line(&self) -> u64 {
        self.line
    }

    pub fn read(&mut self) -> Result<Option<Vec<Field>>, String> {
        self.line = self.lines_read + 1;
        let mut fields = Vec::new();
        let mut field: Vec<u8> = Vec::new();
        let mut quoted = false;
        let mut open = false;
        let mut size = 0;
        let mut buffer = Vec::new();
        loop {
            buffer.clear();
            let read = loop {
                match self.reader.read_until(b'\n', &mut buffer) {
                    Err(error) if error.kind() == ErrorKind::Interrupted => {}
                    result => break result.map_err(|e| e.to_string())?,
                }
            };
            if read == 0 {
                if open {
                    return Err(format!(
                        "Line {}: a quoted value is never closed",
                        self.line
                    ));
                }
                return Ok(None);
            }
            self.lines_read += 1;
            size += read;
            if size > MAX_RECORD {
                return Err(format!(
                    "Line {}: the row is larger than 64 MB. A quote may be missing.",
                    self.line
                ));
            }
            let mut bytes = buffer.iter().copied().peekable();
            while let Some(byte) = bytes.next() {
                if open {
                    if byte != b'"' {
                        field.push(byte);
                    } else if bytes.peek() == Some(&b'"') {
                        bytes.next();
                        field.push(b'"');
                    } else {
                        open = false;
                    }
                } else if byte == b'"' && field.is_empty() && !quoted {
                    open = true;
                    quoted = true;
                } else if byte == self.delimiter {
                    fields.push(self.finish(&mut field, &mut quoted)?);
                } else if byte == b'\n' || (byte == b'\r' && bytes.peek() == Some(&b'\n')) {
                    break;
                } else {
                    field.push(byte);
                }
            }
            if !open {
                fields.push(self.finish(&mut field, &mut quoted)?);
                return Ok(Some(fields));
            }
        }
    }

    fn finish(&self, field: &mut Vec<u8>, quoted: &mut bool) -> Result<Field, String> {
        let text = String::from_utf8(std::mem::take(field))
            .map_err(|_| format!("Line {}: the file is not UTF-8 text", self.line))?;
        Ok(Field {
            text,
            quoted: std::mem::take(quoted),
        })
    }
}

/// Picks the delimiter that occurs most often in the first line, outside of quotes.
pub fn detect_delimiter(first_line: &str) -> char {
    let mut open = false;
    let mut counts = [(',', 0), (';', 0), ('\t', 0), ('|', 0)];
    for c in first_line.chars() {
        if c == '"' {
            open = !open;
        }
        if let Some(entry) = counts.iter_mut().find(|(d, _)| *d == c && !open) {
            entry.1 += 1;
        }
    }
    // The last maximum wins, so the comma goes last.
    counts
        .iter()
        .rev()
        .max_by_key(|(_, count)| *count)
        .map_or(',', |(delimiter, _)| *delimiter)
}

/// Appends a value. A missing value is empty and an empty string is `""`.
pub fn write_field(out: &mut String, value: Option<&str>, delimiter: char) {
    let Some(value) = value else {
        return;
    };
    let special = |c: char| c == delimiter || matches!(c, '"' | '\n' | '\r');
    if value.is_empty() || value.contains(special) {
        out.push('"');
        out.push_str(&value.replace('"', "\"\""));
        out.push('"');
    } else {
        out.push_str(value);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn read_all(text: &str, delimiter: u8) -> Vec<Vec<(String, bool)>> {
        let mut reader = CsvReader::new(text.as_bytes(), delimiter).expect("reader");
        let mut rows = Vec::new();
        while let Some(row) = reader.read().expect("row") {
            rows.push(row.into_iter().map(|f| (f.text, f.quoted)).collect());
        }
        rows
    }

    #[test]
    fn csv_round_trip_keeps_every_value_test() {
        let values = [
            Some("plain"),
            Some(""),
            None,
            Some("a,b"),
            Some("say \"hi\""),
            Some("two\r\nlines\n"),
            Some("việt"),
            Some("NULL"),
        ];
        let mut text = String::from("\u{feff}");
        for (index, value) in values.iter().enumerate() {
            if index > 0 {
                text.push(',');
            }
            write_field(&mut text, *value, ',');
        }
        text.push_str("\r\nlast");
        let rows = read_all(&text, b',');
        let back: Vec<Option<&str>> = rows[0]
            .iter()
            .map(|(text, quoted)| (*quoted || !text.is_empty()).then_some(text.as_str()))
            .collect();
        assert_eq!(back, values);
        assert_eq!(rows[1], [("last".to_string(), false)]);
    }

    #[test]
    fn csv_errors_name_the_line_test() {
        let mut reader = CsvReader::new("a\n\"b\nc".as_bytes(), b',').expect("reader");
        reader.read().expect("first");
        let error = reader.read().expect_err("open quote");
        assert!(error.starts_with("Line 2:"), "{error}");
    }

    #[test]
    fn delimiter_detection_test() {
        assert_eq!(detect_delimiter("a;b;c,d"), ';');
        assert_eq!(detect_delimiter("a\tb"), '\t');
        assert_eq!(detect_delimiter("\"a;b;c\",d"), ',');
        assert_eq!(detect_delimiter("single"), ',');
    }
}

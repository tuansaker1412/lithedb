use std::ops::Range;

use crate::config::connection::DriverType;

/// A statement inside a script. Offsets count UTF-16 units, like text positions in Qt.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SqlStatement {
    pub text: String,
    pub start: usize,
    pub end: usize,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Token {
    Space,
    Comment,
    Quoted,
    Word,
    Operator,
    Punctuation,
    Delimiter,
}

struct Lexer<'a> {
    sql: &'a str,
    driver: &'a DriverType,
    delimiter: String,
}

fn is_word_char(c: char) -> bool {
    c.is_alphanumeric() || c == '_' || c == '$'
}

fn is_operator_char(c: char) -> bool {
    "+-*/<>=~!@#%^&|?:".contains(c)
}

impl<'a> Lexer<'a> {
    fn new(driver: &'a DriverType, sql: &'a str) -> Self {
        Self {
            sql,
            driver,
            delimiter: ";".to_string(),
        }
    }

    fn mysql(&self) -> bool {
        *self.driver == DriverType::MySQL
    }

    fn postgres(&self) -> bool {
        *self.driver == DriverType::PostgreSQL
    }

    fn line_end(&self, from: usize) -> usize {
        self.sql[from..]
            .find('\n')
            .map_or(self.sql.len(), |offset| from + offset)
    }

    fn next(&self, start: usize) -> Option<(Token, usize)> {
        let rest = &self.sql[start..];
        let first = rest.chars().next()?;
        if rest.starts_with(&self.delimiter) {
            return Some((Token::Delimiter, start + self.delimiter.len()));
        }
        if first.is_whitespace() {
            let end = rest
                .find(|c: char| !c.is_whitespace())
                .unwrap_or(rest.len());
            return Some((Token::Space, start + end));
        }
        if self.starts_line_comment(rest) {
            return Some((Token::Comment, self.line_end(start)));
        }
        if rest.starts_with("/*") {
            return Some((Token::Comment, self.block_comment_end(start)));
        }
        match first {
            '\'' | '"' => {
                let backslash = self.mysql() || (first == '\'' && self.is_escape_string(start));
                return Some((Token::Quoted, self.quoted_end(start, first, backslash)));
            }
            '`' if !self.postgres() => {
                return Some((Token::Quoted, self.quoted_end(start, '`', false)));
            }
            '[' if *self.driver == DriverType::SQLite => {
                return Some((Token::Quoted, self.quoted_end(start, ']', false)));
            }
            '$' if self.postgres() => {
                if let Some(end) = self.dollar_quote_end(start) {
                    return Some((Token::Quoted, end));
                }
            }
            _ => {}
        }
        if is_word_char(first) {
            let mut end = start;
            for c in rest.chars() {
                if !is_word_char(c) || (end > start && self.sql[end..].starts_with(&self.delimiter))
                {
                    break;
                }
                end += c.len_utf8();
            }
            return Some((Token::Word, end));
        }
        if is_operator_char(first) {
            return Some((Token::Operator, self.operator_end(start)));
        }
        Some((Token::Punctuation, start + first.len_utf8()))
    }

    fn starts_line_comment(&self, rest: &str) -> bool {
        if self.mysql() {
            return rest.starts_with('#')
                || (rest.starts_with("--")
                    && rest[2..].chars().next().is_none_or(char::is_whitespace));
        }
        rest.starts_with("--")
    }

    fn block_comment_end(&self, start: usize) -> usize {
        let bytes = self.sql.as_bytes();
        let mut depth = 1;
        let mut i = start + 2;
        while i < bytes.len() {
            if bytes[i..].starts_with(b"*/") {
                depth -= 1;
                i += 2;
                if depth == 0 {
                    return i;
                }
            } else if self.postgres() && bytes[i..].starts_with(b"/*") {
                depth += 1;
                i += 2;
            } else {
                i += 1;
            }
        }
        bytes.len()
    }

    fn is_escape_string(&self, start: usize) -> bool {
        let mut before = self.sql[..start].chars().rev();
        self.postgres()
            && matches!(before.next(), Some('e' | 'E'))
            && !before.next().is_some_and(is_word_char)
    }

    fn quoted_end(&self, start: usize, quote: char, backslash: bool) -> usize {
        let mut chars = self.sql[start + 1..].char_indices().peekable();
        while let Some((offset, c)) = chars.next() {
            if backslash && c == '\\' {
                chars.next();
            } else if c == quote {
                if chars.peek().is_some_and(|(_, next)| *next == quote) {
                    chars.next();
                } else {
                    return start + 1 + offset + c.len_utf8();
                }
            }
        }
        self.sql.len()
    }

    fn dollar_quote_end(&self, start: usize) -> Option<usize> {
        let rest = &self.sql[start..];
        let tag_len = rest[1..].find('$')? + 2;
        let tag = &rest[..tag_len];
        let name = &tag[1..tag_len - 1];
        if name.starts_with(|c: char| c.is_ascii_digit())
            || !name.chars().all(|c| c.is_alphanumeric() || c == '_')
        {
            return None;
        }
        Some(
            rest[tag_len..]
                .find(tag)
                .map_or(self.sql.len(), |offset| start + 2 * tag_len + offset),
        )
    }

    /// Follows the PostgreSQL rule that `=-` is two operators, while `@-` is one.
    fn operator_end(&self, start: usize) -> usize {
        let mut end = start;
        for c in self.sql[start..].chars() {
            let rest = &self.sql[end..];
            if !is_operator_char(c)
                || (end > start
                    && (rest.starts_with("/*")
                        || self.starts_line_comment(rest)
                        || rest.starts_with(&self.delimiter)))
            {
                break;
            }
            end += c.len_utf8();
        }
        let special = |text: &str| text.contains(|c| "~!@#%^&|?".contains(c));
        while end > start + 1
            && self.sql[..end].ends_with(['+', '-'])
            && !special(&self.sql[start..end])
        {
            end -= 1;
        }
        end
    }
}

/// Tracks bodies such as `BEGIN ... END`, whose inner semicolons do not end the statement.
#[derive(Default)]
struct BodyTracker {
    first: String,
    previous: String,
    routine: bool,
    in_body: bool,
    depth: i32,
    after_delimiter: bool,
    ends_trigger: bool,
}

impl BodyTracker {
    fn word(&mut self, driver: &DriverType, word: &str) {
        let word = word.to_ascii_lowercase();
        if self.first.is_empty() {
            self.first = word.clone();
        }
        self.ends_trigger = self.after_delimiter && word == "end";
        self.after_delimiter = false;
        let creates = self.first == "create";
        match driver {
            DriverType::SQLite => self.routine |= creates && word == "trigger",
            DriverType::MySQL => {
                self.routine |= creates
                    && matches!(
                        word.as_str(),
                        "procedure" | "function" | "trigger" | "event"
                    );
                self.in_body |= self.routine && word == "begin";
            }
            DriverType::PostgreSQL => {
                if creates && self.previous == "begin" && word == "atomic" {
                    self.in_body = true;
                    self.depth = 1;
                }
            }
        }
        if self.in_body {
            match word.as_str() {
                "begin" => self.depth += 1,
                "case" if self.previous != "end" => self.depth += 1,
                "end" => self.depth -= 1,
                // `END IF` closes an IF, which was never counted.
                "if" | "loop" | "while" | "repeat" if self.previous == "end" => self.depth += 1,
                _ => {}
            }
        }
        self.previous = word;
    }

    fn other(&mut self) {
        self.after_delimiter = false;
        self.ends_trigger = false;
        self.previous.clear();
    }

    /// Whether a delimiter seen now ends the statement.
    fn finished(&mut self, driver: &DriverType) -> bool {
        let finished = if *driver == DriverType::SQLite && self.routine {
            self.ends_trigger
        } else {
            self.depth <= 0
        };
        self.after_delimiter = true;
        self.ends_trigger = false;
        self.previous.clear();
        finished
    }

    fn has_body(&self) -> bool {
        self.routine || self.in_body
    }
}

struct Piece {
    range: Range<usize>,
    /// End of the delimiter that follows, or the end of the script.
    stop: usize,
    has_body: bool,
}

fn pieces(driver: &DriverType, sql: &str) -> Vec<Piece> {
    let mut lexer = Lexer::new(driver, sql);
    let mut out = Vec::new();
    let mut tracker = BodyTracker::default();
    let mut content: Option<Range<usize>> = None;
    let mut position = 0;

    while let Some((token, end)) = lexer.next(position) {
        let text = &sql[position..end];
        // `/*! ... */` is code that MySQL runs.
        let ignored = token == Token::Space
            || (token == Token::Comment && !(lexer.mysql() && text.starts_with("/*!")));
        if content.is_none() && lexer.mysql() && text.eq_ignore_ascii_case("delimiter") {
            let line_end = lexer.line_end(end);
            if let Some(delimiter) = sql[end..line_end].split_whitespace().next() {
                lexer.delimiter = delimiter.to_string();
            }
            position = line_end;
            continue;
        }
        match token {
            Token::Delimiter => {
                let custom = lexer.delimiter != ";";
                if content.is_none() || custom || tracker.finished(driver) {
                    if let Some(range) = content.take() {
                        out.push(Piece {
                            range,
                            stop: end,
                            has_body: tracker.has_body(),
                        });
                    }
                    tracker = BodyTracker::default();
                }
            }
            Token::Word => tracker.word(driver, text),
            _ if !ignored => tracker.other(),
            _ => {}
        }
        if !ignored && token != Token::Delimiter {
            content = Some(content.map_or(position, |c| c.start)..end);
        } else if token == Token::Delimiter {
            if let Some(range) = &mut content {
                range.end = end;
            }
        }
        position = end;
    }
    if let Some(range) = content {
        out.push(Piece {
            range,
            stop: sql.len(),
            has_body: tracker.has_body(),
        });
    }
    out
}

fn utf16_len(text: &str) -> usize {
    text.encode_utf16().count()
}

fn byte_offset(sql: &str, utf16: usize) -> usize {
    let mut units = 0;
    for (offset, c) in sql.char_indices() {
        if units >= utf16 {
            return offset;
        }
        units += c.len_utf16();
    }
    sql.len()
}

fn to_statement(sql: &str, range: &Range<usize>) -> SqlStatement {
    let text = sql[range.clone()].to_string();
    let start = utf16_len(&sql[..range.start]);
    SqlStatement {
        end: start + utf16_len(&text),
        start,
        text,
    }
}

pub fn split(driver: &DriverType, sql: &str) -> Vec<SqlStatement> {
    let mut start = 0;
    let mut start_utf16 = 0;
    pieces(driver, sql)
        .iter()
        .map(|piece| {
            start_utf16 += utf16_len(&sql[start..piece.range.start]);
            start = piece.range.start;
            let text = sql[piece.range.clone()].to_string();
            SqlStatement {
                start: start_utf16,
                end: start_utf16 + utf16_len(&text),
                text,
            }
        })
        .collect()
}

/// The statement the cursor is in. A cursor behind a delimiter on the same line still
/// belongs to the statement that ends there.
pub fn statement_at(driver: &DriverType, sql: &str, cursor: usize) -> Option<SqlStatement> {
    let cursor = byte_offset(sql, cursor);
    let pieces = pieces(driver, sql);
    let index = pieces
        .iter()
        .position(|piece| {
            cursor <= piece.stop
                || sql[piece.stop..cursor]
                    .chars()
                    .all(|c| c.is_whitespace() && c != '\n')
        })
        .or(pieces.len().checked_sub(1))?;
    Some(to_statement(sql, &pieces[index].range))
}

/// Everything that carries meaning, used to prove that formatting changed only whitespace.
fn significant_tokens<'a>(driver: &'a DriverType, sql: &'a str) -> Vec<&'a str> {
    let lexer = Lexer::new(driver, sql);
    let mut position = 0;
    let mut out = Vec::new();
    while let Some((token, end)) = lexer.next(position) {
        if token != Token::Space {
            out.push(sql[position..end].trim_end());
        }
        position = end;
    }
    out
}

/// Formats each statement and keeps the text between statements. A statement is left as it
/// is when formatting would change anything other than whitespace.
pub fn format(driver: &DriverType, sql: &str) -> String {
    let options = sqlformat::FormatOptions {
        indent: sqlformat::Indent::Spaces(2),
        uppercase: false,
        lines_between_queries: 1,
    };
    let mut out = String::with_capacity(sql.len());
    let mut position = 0;
    for piece in pieces(driver, sql) {
        let text = &sql[piece.range.clone()];
        out.push_str(&sql[position..piece.range.start]);
        position = piece.range.end;
        if piece.has_body {
            out.push_str(text);
            continue;
        }
        let formatted = sqlformat::format(text, &sqlformat::QueryParams::None, options);
        if significant_tokens(driver, text) == significant_tokens(driver, &formatted) {
            out.push_str(&formatted);
        } else {
            out.push_str(text);
        }
    }
    out.push_str(&sql[position..]);
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use DriverType::{MySQL, PostgreSQL, SQLite};

    fn texts(driver: &DriverType, sql: &str) -> Vec<String> {
        split(driver, sql).into_iter().map(|s| s.text).collect()
    }

    #[test]
    fn splits_outside_of_quotes_and_comments_test() {
        let sql = "SELECT ';' ; -- a;b\nSELECT \"x;y\" /* ; */;\n;; SELECT 'it''s;'";
        for driver in [PostgreSQL, MySQL, SQLite] {
            assert_eq!(
                texts(&driver, sql),
                ["SELECT ';'", "SELECT \"x;y\"", "SELECT 'it''s;'"]
            );
        }
        assert!(texts(&PostgreSQL, " -- only a comment\n;").is_empty());
    }

    #[test]
    fn splits_postgres_dollar_quotes_test() {
        let function = "CREATE FUNCTION f() RETURNS int AS $body$ BEGIN; RETURN $1; END; $body$ LANGUAGE plpgsql";
        assert_eq!(
            texts(
                &PostgreSQL,
                &format!("{function}; SELECT $$a;b$$; SELECT $1")
            ),
            [function, "SELECT $$a;b$$", "SELECT $1"]
        );
        assert_eq!(
            texts(&PostgreSQL, r"SELECT E'\';', '\'; SELECT 2"),
            [r"SELECT E'\';', '\'", "SELECT 2"]
        );
        assert_eq!(texts(&PostgreSQL, "/* a /* b; */ c; */ SELECT 1").len(), 1);
        let atomic = "CREATE FUNCTION f() RETURNS int BEGIN ATOMIC SELECT CASE WHEN true THEN 1 END; SELECT 2; END";
        assert_eq!(
            texts(&PostgreSQL, &format!("{atomic}; SELECT 1")),
            [atomic, "SELECT 1"]
        );
        assert_eq!(
            texts(&PostgreSQL, "BEGIN; SELECT 1; END; SELECT 2").len(),
            4
        );
    }

    #[test]
    fn splits_mysql_routines_and_delimiters_test() {
        let body = "CREATE PROCEDURE p() BEGIN IF 1 THEN SELECT 1; END IF; SELECT CASE 1 WHEN 1 THEN 2 END; END";
        assert_eq!(
            texts(&MySQL, &format!("{body}; SELECT 1")),
            [body, "SELECT 1"]
        );
        assert_eq!(
            texts(
                &MySQL,
                "DELIMITER $$\nCREATE TRIGGER t BEGIN SELECT 1; END$$\nDELIMITER ;\nSELECT 'a\\';'; SELECT 2 # x;y"
            ),
            [
                "CREATE TRIGGER t BEGIN SELECT 1; END",
                "SELECT 'a\\';'",
                "SELECT 2"
            ]
        );
        assert_eq!(texts(&MySQL, "SELECT 5--1; SELECT 2").len(), 2);
        assert_eq!(texts(&MySQL, "/*!40101 SET NAMES utf8 */;").len(), 1);
    }

    #[test]
    fn splits_sqlite_triggers_test() {
        let trigger = "CREATE TEMP TRIGGER t AFTER INSERT ON a BEGIN SELECT CASE 1 WHEN 1 THEN 2 END; DELETE FROM b; END";
        assert_eq!(
            texts(&SQLite, &format!("{trigger}; SELECT [a;b] FROM t")),
            [trigger, "SELECT [a;b] FROM t"]
        );
    }

    #[test]
    fn finds_statement_at_cursor_in_utf16_units_test() {
        let sql = "SELECT '😀é';  \n\n-- second\nSELECT 2;\nSELECT 3";
        let at = |cursor| statement_at(&PostgreSQL, sql, cursor).unwrap().text;
        assert_eq!(at(0), "SELECT '😀é'");
        assert_eq!(at(15), "SELECT '😀é'");
        assert_eq!(at(17), "SELECT 2");
        assert_eq!(at(1000), "SELECT 3");
        assert_eq!(statement_at(&PostgreSQL, "  ", 1), None);

        let second = &split(&PostgreSQL, sql)[1];
        let units: Vec<u16> = sql.encode_utf16().collect();
        assert_eq!(
            String::from_utf16(&units[second.start..second.end]).unwrap(),
            "SELECT 2"
        );
    }

    #[test]
    fn formatting_only_changes_whitespace_test() {
        let sql = "select a,b from t where a=-1 and c->>'x'='1  2'; -- keep\nselect 2";
        let formatted = format(&PostgreSQL, sql);
        assert!(
            formatted.contains("select\n  a,\n  b\nfrom\n  t"),
            "{formatted}"
        );
        assert!(formatted.contains("'1  2'"));
        assert!(formatted.contains("-- keep"));
        assert_eq!(
            significant_tokens(&PostgreSQL, sql),
            significant_tokens(&PostgreSQL, &formatted)
        );
        let body = "CREATE FUNCTION f() RETURNS int AS $$ begin  return 1; end $$ LANGUAGE plpgsql";
        assert!(format(&PostgreSQL, body).contains("$$ begin  return 1; end $$"));
    }
}

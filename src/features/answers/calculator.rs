//! The arithmetic parser behind the calculator, unit sums and conversions.

use std::f64::consts::{E, PI};

use crate::features::answers::{
    conversions::Rates,
    dates::among,
    questions::after,
    units::{
        ANGLE, HEAT, LENGTH, MONEY, Quantity, TIME, currency, into_unit, number, physical_unit,
        power_of, product, scale_of, symbol,
    },
};
use crate::search::ranking::lower;

/// Longest query, in bytes, that is worth parsing.
const MAX_TEXT: usize = 256;
const MAX_DEPTH: u64 = 32;

/// Characters that end a word although every other non-ASCII one belongs to it.
const MARKS: [&str; 6] = ["²", "³", "×", "÷", "→", "·"];

/// A cursor over lower-case text.
#[derive(Debug, Clone)]
pub(crate) struct Formula<'a> {
    text: &'a str,
    pos: usize,
    rates: &'a Rates,
    /// Whether a name such as "pound" means money before it means a physical unit.
    money: bool,
    /// Whether commas separate arguments instead of digits.
    args: bool,
}

#[derive(Debug, Clone)]
pub(crate) struct Solution {
    pub(crate) result: Quantity,
    pub(crate) source: Option<Quantity>,
    /// The finished answer when it is not a plain number, such as "0xff".
    pub(crate) text: String,
    pub(crate) converted: bool,
}

impl Solution {
    pub(crate) fn new(result: Quantity) -> Self {
        Self {
            result,
            source: None,
            text: String::new(),
            converted: false,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Operator {
    Add,
    Subtract,
    Multiply,
    Divide,
    Modulo,
    /// "300 km at 110 km/h": divides or multiplies, whichever gives a time or a price.
    At,
    Power,
}

impl Operator {
    fn precedence(self) -> u8 {
        match self {
            Self::Add | Self::Subtract => 1,
            Self::Multiply | Self::Divide | Self::Modulo | Self::At => 2,
            Self::Power => 4,
        }
    }
}

pub(crate) fn letter(b: u8) -> bool {
    b >= 128 || matches!(b, b'a'..=b'z' | b'\'' | b'"' | b'$')
}

/// Where the word starting at byte `from` of `text` ends.
pub(crate) fn word_end(text: &str, from: usize) -> usize {
    let mut at = from;
    while let Some(&b) = text.as_bytes().get(at) {
        let mark = b >= 128
            && MARKS
                .iter()
                .any(|mark| text.as_bytes()[at..].starts_with(mark.as_bytes()));
        if !letter(b) || mark {
            break;
        }
        at += 1;
    }
    at
}

/// Reads digits written with either decimal mark and with or without thousands separators.
pub(crate) fn digits_value(raw: &str) -> Option<f64> {
    let commas = raw.matches(',').count();
    let dots = raw.matches('.').count();
    let (mark, other) = if commas > 0 && (dots == 0 || raw.find(',') < raw.find('.')) {
        (',', '.')
    } else {
        ('.', ',')
    };
    let groups: Vec<&str> = raw.split(mark).collect();
    let last = groups.len() - 1;
    let grouped = last > 0
        && !groups[0].is_empty()
        && groups[0].len() <= 3
        && groups[0] != "0"
        && groups.iter().enumerate().skip(1).all(|(i, group)| {
            let whole = if i == last { group.find(other) } else { None };
            whole.unwrap_or(group.len()) == 3
        });
    if grouped && (mark == ',' || groups.len() > 2) {
        raw.replace(mark, "").replace(',', ".").parse().ok()
    } else if commas == 1 && dots == 0 {
        raw.replace(',', ".").parse().ok()
    } else if commas > 0 {
        None
    } else {
        raw.parse().ok()
    }
}

impl<'a> Formula<'a> {
    pub(crate) fn new(text: &'a str, rates: &'a Rates) -> Self {
        Self {
            text,
            pos: 0,
            rates,
            money: true,
            args: false,
        }
    }

    /// Reads ambiguous names as physical units first when `money` is false.
    pub(crate) fn with_money(mut self, money: bool) -> Self {
        self.money = money;
        self
    }

    fn byte(&self, at: usize) -> Option<u8> {
        self.text.as_bytes().get(at).copied()
    }

    fn digit_at(&self, at: usize) -> bool {
        self.byte(at).is_some_and(|b| b.is_ascii_digit())
    }

    fn skip_digits(&self, mut at: usize) -> usize {
        while self.digit_at(at) {
            at += 1;
        }
        at
    }

    /// Skips spaces and returns the next byte, or `None` at the end.
    pub(crate) fn peek(&mut self) -> Option<u8> {
        while self.byte(self.pos) == Some(b' ') {
            self.pos += 1;
        }
        self.byte(self.pos)
    }

    /// Consumes `b` when it is next.
    fn accept(&mut self, b: u8) -> bool {
        let found = self.peek() == Some(b);
        if found {
            self.pos += 1;
        }
        found
    }

    pub(crate) fn word_at(&mut self) -> &'a str {
        self.peek();
        &self.text[self.pos..word_end(self.text, self.pos)]
    }

    fn take(&mut self, words: &[&str]) -> bool {
        let word = self.word_at();
        let found = words.contains(&word);
        if found {
            self.pos += word.len();
        }
        found
    }

    fn literal(&mut self) -> Option<f64> {
        let start = self.pos;
        let rest = &self.text[start..];
        for (prefix, base) in [("0x", 16), ("0b", 2)] {
            if !rest.starts_with(prefix) {
                continue;
            }
            let mut end = start + prefix.len();
            while matches!(self.byte(end), Some(b'0'..=b'9' | b'a'..=b'f')) {
                end += 1;
            }
            self.pos = end;
            let value = u64::from_str_radix(&self.text[start + prefix.len()..end], base).ok()?;
            return Some(value as f64);
        }
        while let Some(b) = self.byte(self.pos) {
            let separator = b == b',' && !self.args && self.digit_at(self.pos + 1);
            if !(b.is_ascii_digit() || b == b'.' || separator) {
                break;
            }
            self.pos += 1;
        }
        if start == self.pos {
            return None;
        }
        let mut value = digits_value(&self.text[start..self.pos])?;
        if self.byte(self.pos) == Some(b'e') {
            let mut from = self.pos + 1;
            if matches!(self.byte(from), Some(b'-' | b'+')) {
                from += 1;
            }
            let end = self.skip_digits(from);
            if end > from {
                value = self.text[start..end].replace(',', ".").parse().ok()?;
                self.pos = end;
            }
        }
        if self.byte(self.pos) == Some(b'k') && word_end(self.text, self.pos) == self.pos + 1 {
            self.pos += 1;
            value *= 1000.0;
        }
        let end = self.pos;
        let word = self.word_at();
        let factor = match word {
            "hundred" | "hundrede" => 100.0,
            "thousand" | "tusind" | "tusinde" => 1000.0,
            "million" | "millions" | "mio" | "millioner" => 1.0e6,
            "billion" | "billions" | "bn" | "mia" | "milliard" | "milliarder" => 1.0e9,
            "trillion" => 1.0e12,
            "dozen" => 12.0,
            _ => {
                self.pos = end;
                return Some(value);
            }
        };
        self.pos += word.len();
        Some(value * factor)
    }

    fn named_unit(&self, name: &str) -> Option<Quantity> {
        if self.money {
            currency(name, self.rates).or_else(|| physical_unit(name))
        } else {
            physical_unit(name).or_else(|| currency(name, self.rates))
        }
    }

    /// Reads the longest unit name here, up to three words, with an optional square or cube.
    fn unit_at(&mut self) -> Option<Quantity> {
        self.peek();
        let start = self.pos;
        let first = word_end(self.text, start);
        let word = &self.text[start..first];
        if word.is_empty() || among(word, "to of as x mod at per") {
            return None;
        }
        if word == "in" {
            let rest = self.text[first..].trim_ascii();
            let next = &rest[..word_end(rest, 0)];
            if !next.is_empty() && !among(next, "in to as x") {
                return None;
            }
        }
        let mut ends = vec![first];
        match self.byte(first) {
            Some(b'/') => ends.push(word_end(self.text, first + 1)),
            Some(b'.') => ends.push(first + 1),
            _ => {}
        }
        let mut at = first;
        for _ in 0..2 {
            if self.byte(at) != Some(b' ') {
                break;
            }
            let end = word_end(self.text, at + 1);
            if end == at + 1 {
                break;
            }
            ends.push(end);
            at = end;
        }
        let (end, found) = ends
            .into_iter()
            .rev()
            .find_map(|end| Some((end, self.named_unit(&self.text[start..end])?)))?;
        self.pos = end;
        if found.dims != LENGTH || word == "'" || word == "\"" {
            return Some(found);
        }
        let marks = [("²", 2), ("^2", 2), ("2", 2), ("³", 3), ("^3", 3), ("3", 3)];
        for (mark, power) in marks {
            let next = end + mark.len();
            if self.text[end..].starts_with(mark) && !self.digit_at(next) {
                self.pos = next;
                return Some(power_of(&found, power));
            }
        }
        Some(found)
    }

    fn arguments(&mut self, depth: u64) -> Option<Vec<Quantity>> {
        let mut list = Vec::new();
        let bracket = self.accept(b'(');
        let before = self.args;
        self.args = true;
        loop {
            list.push(plainly(self.expression(0, depth + 1)?));
            if self.accept(b',') || self.accept(b';') {
                self.take(&["and", "og"]);
            } else if !self.take(&["and", "og"]) {
                break;
            }
        }
        self.args = before;
        (!bracket || self.accept(b')')).then_some(list)
    }

    fn call(&mut self, name: &str, depth: u64) -> Option<Quantity> {
        self.take(&["of", "af"]);
        if among(name, "min max sum average avg mean median gcd lcm round") {
            return gathered(name, &self.arguments(depth)?);
        }
        let mut x = plainly(self.expression(3, depth + 1)?);
        if x.dims == ANGLE && among(name, "sin cos tan") {
            x = number(x.value * scale_of(&x));
        }
        let keeps_unit = match name {
            "abs" => Some(x.value.abs()),
            "floor" => Some(x.value.floor()),
            "ceil" => Some(x.value.ceil()),
            _ => None,
        };
        if let Some(value) = keeps_unit {
            return Some(Quantity { value, ..x });
        }
        let v = x.value;
        if x.dims != 0 || (name == "sqrt" && v < 0.0) {
            return None;
        }
        Some(number(match name {
            "factorial" => factorial(v)?,
            "sqrt" => v.sqrt(),
            "cbrt" => v.cbrt(),
            "sin" => v.sin(),
            "cos" => v.cos(),
            "tan" => v.tan(),
            "asin" => v.asin(),
            "acos" => v.acos(),
            "atan" => v.atan(),
            "sinh" => v.sinh(),
            "cosh" => v.cosh(),
            "tanh" => v.tanh(),
            "ln" => v.ln(),
            "log" => v.log10(),
            _ => v.exp(),
        }))
    }

    /// Gives `value` the unit that follows, adding smaller parts as in "5 ft 10 in".
    fn measured(&mut self, value: f64) -> Option<Quantity> {
        let end = self.pos;
        let mut out = match self.unit_at() {
            Some(unit) => Quantity { value, ..unit },
            None => {
                self.pos = end;
                number(value)
            }
        };
        while out.dims != 0 && out.dims != MONEY {
            let mark = self.pos;
            self.take(&["and", "og"]);
            if !self.peek().is_some_and(|b| b.is_ascii_digit()) {
                self.pos = mark;
                break;
            }
            let more = self.literal()?;
            if let Some(unit) = self.unit_at() {
                if unit.dims != out.dims {
                    return None;
                }
                out.value += more * scale_of(&unit) / scale_of(&out);
            } else if out.parts[0].symbol == "ft" {
                out.value += more / 12.0;
            } else {
                return None;
            }
        }
        Some(out)
    }

    pub(crate) fn operand(&mut self, depth: u64) -> Option<Quantity> {
        match self.peek() {
            Some(b'(') => {
                self.pos += 1;
                let before = self.args;
                self.args = false;
                let inner = self.expression(0, depth + 1)?;
                self.args = before;
                return self.accept(b')').then_some(inner);
            }
            Some(sign @ (b'-' | b'+')) => {
                self.pos += 1;
                let mut signed = self.expression(3, depth + 1)?;
                if sign == b'-' {
                    signed.value = -signed.value;
                }
                return Some(signed);
            }
            Some(b'0'..=b'9' | b'.') => {
                let value = self.literal()?;
                return self.measured(value);
            }
            _ => {}
        }
        let word = self.word_at();
        if word == "pi" || word == "π" {
            self.pos += word.len();
            return Some(number(PI));
        }
        if word == "e" {
            self.pos += word.len();
            return Some(number(E));
        }
        if function_name(word) {
            let back = self.pos;
            self.pos += word.len();
            if let Some(result) = self.call(word, depth) {
                return Some(result);
            }
            self.pos = back;
            // "min" is also a minute.
            if word != "min" {
                return None;
            }
        }
        let mut q = self.unit_at()?;
        if q.dims == MONEY && self.peek().is_some_and(|b| b.is_ascii_digit()) {
            q.value = self.literal()?;
        }
        Some(q)
    }

    /// The operator that comes next and its length, which is zero for an implied product.
    fn operator(&mut self) -> Option<(Operator, usize)> {
        let op = self.peek()?;
        let rest = &self.text[self.pos..];
        if rest.starts_with("**") {
            return Some((Operator::Power, 2));
        }
        if rest.starts_with('×') || rest.starts_with('·') {
            return Some((Operator::Multiply, 2));
        }
        if rest.starts_with('÷') {
            return Some((Operator::Divide, 2));
        }
        match op {
            b'+' => return Some((Operator::Add, 1)),
            b'-' => return Some((Operator::Subtract, 1)),
            b'*' => return Some((Operator::Multiply, 1)),
            b'/' => return Some((Operator::Divide, 1)),
            b'^' => return Some((Operator::Power, 1)),
            b'@' => return Some((Operator::At, 1)),
            b'(' => return Some((Operator::Multiply, 0)),
            _ => {}
        }
        let word = self.word_at();
        let operator = match word {
            "x" | "of" | "af" => Operator::Multiply,
            "per" => Operator::Divide,
            "mod" => Operator::Modulo,
            "at" => Operator::At,
            _ => return None,
        };
        Some((operator, word.len()))
    }

    /// Reads operators that bind tighter than `level`.
    fn expression(&mut self, level: u8, depth: u64) -> Option<Quantity> {
        if depth > MAX_DEPTH {
            return None;
        }
        let mut value = self.operand(depth)?;
        loop {
            let op = self.peek();
            if op == Some(b'%') && !value.percent && value.dims == 0 {
                self.pos += 1;
                value.percent = true;
                continue;
            }
            if op == Some(b'!') && value.dims == 0 {
                self.pos += 1;
                value = number(factorial(value.value)?);
                continue;
            }
            let raised = [("²", 2), ("³", 3)]
                .into_iter()
                .find(|(mark, _)| self.text[self.pos..].starts_with(mark));
            if let Some((mark, power)) = raised {
                self.pos += mark.len();
                value = power_of(&plainly(value), power);
                continue;
            }
            let Some((operator, len)) = self.operator() else {
                break;
            };
            if operator.precedence() <= level {
                break;
            }
            self.pos += len;
            // Powers group to the right, so their right side may hold another one.
            let tight = if operator == Operator::Power {
                3
            } else {
                operator.precedence()
            };
            let rhs = self.expression(tight, depth + 1)?;
            value = apply(operator, value, rhs)?;
        }
        Some(value)
    }

    fn target_unit(&self, name: &str, source: &Quantity) -> Option<Quantity> {
        let mut target =
            Formula::new(name, self.rates).with_money(source.dims == MONEY || self.money);
        let q = target.expression(0, 0)?;
        if target.peek().is_some() || q.value != 1.0 || q.dims == 0 {
            return None;
        }
        if q.dims == source.dims {
            return Some(q);
        }
        source
            .parts
            .iter()
            .filter(|part| part.power < 0)
            .map(|part| {
                let per = Quantity {
                    parts: vec![part.clone()],
                    dims: part.dims.saturating_mul(part.power),
                    ..Quantity::default()
                };
                product(&q, &per, 1)
            })
            .find(|over| over.dims == source.dims)
    }

    fn attempt(&mut self) -> Option<Solution> {
        let q = self.expression(0, 0)?;
        if !q.value.is_finite() {
            return None;
        }
        if self.peek().is_none() {
            return Some(Solution::new(q));
        }
        let rest = after(
            &self.text[self.pos..],
            &["to ", "into ", "in ", "as ", "til ", "i "],
        )?;
        let name = after(rest, &["a ", "an ", "the "]).unwrap_or(rest);
        let source = plainly(q);
        if among(name, "% percent percentage procent") {
            return (source.dims == 0).then(|| Solution {
                converted: true,
                ..Solution::new(Quantity {
                    value: source.value * 100.0,
                    percent: true,
                    ..Quantity::default()
                })
            });
        }
        if source.dims == 0 {
            let text = match name {
                "fraction" => as_fraction(source.value),
                "decimal" | "number" => String::new(),
                _ => {
                    let base = match name {
                        "hex" | "hexadecimal" => 16,
                        "binary" | "bin" => 2,
                        "octal" => 8,
                        _ => after(name, &["base "])?.parse().ok()?,
                    };
                    if !(2..=36).contains(&base) {
                        return None;
                    }
                    in_base(whole(&source)?, base)
                }
            };
            return Some(Solution {
                text,
                converted: true,
                ..Solution::new(source)
            });
        }
        let spelled = among(name, "timespan mixed hms")
            || name == "hours and minutes"
            || name == "timer og minutter";
        if source.dims == TIME && spelled {
            return Some(Solution {
                text: timespan(source.value * scale_of(&source)),
                converted: true,
                ..Solution::new(source)
            });
        }
        let target = self.target_unit(name, &source)?;
        let result = into_unit(&source, &target)?;
        if symbol(&result) == symbol(&source) || !result.value.is_finite() {
            return None;
        }
        Some(Solution {
            source: Some(source),
            converted: true,
            ..Solution::new(result)
        })
    }
}

fn plainly(q: Quantity) -> Quantity {
    if q.percent {
        number(q.value / 100.0)
    } else {
        q
    }
}

/// `a + b` when `sign` is 1 and `a - b` when it is -1. A percentage is taken of `a`.
fn combine(a: Quantity, b: Quantity, sign: f64) -> Option<Quantity> {
    let mut out = a;
    if b.percent && !out.percent {
        out.value *= 1.0 + sign * b.value / 100.0;
    } else if out.dims == b.dims {
        out.value += sign
            * (if out.dims == 0 {
                b.value
            } else {
                b.value * scale_of(&b) / scale_of(&out)
            });
    } else if b.dims == 0 && out.dims == MONEY {
        out.value += sign * b.value;
    } else if out.dims == 0 && b.dims == MONEY {
        return Some(Quantity {
            value: out.value + sign * b.value,
            ..b
        });
    } else {
        return None;
    }
    Some(out)
}

fn apply(operator: Operator, left: Quantity, right: Quantity) -> Option<Quantity> {
    match operator {
        Operator::Add => return combine(left, right, 1.0),
        Operator::Subtract => return combine(left, right, -1.0),
        _ => {}
    }
    let left = plainly(left);
    let right = plainly(right);
    if operator == Operator::Power {
        if right.dims != 0 {
            return None;
        }
        if left.dims == 0 {
            return Some(number(left.value.powf(right.value)));
        }
        if right.value.fract() != 0.0 || right.value.abs() > 4.0 {
            return None;
        }
        return Some(power_of(&left, right.value as i64));
    }
    if operator == Operator::Modulo {
        if left.dims != 0 || right.dims != 0 || right.value == 0.0 {
            return None;
        }
        return Some(number(left.value.rem_euclid(right.value)));
    }
    if (operator != Operator::Multiply && right.value == 0.0)
        || (left.dims == HEAT && right.dims != 0)
    {
        return None;
    }
    if operator == Operator::At {
        if left.dims == 0 || right.dims == 0 {
            return None;
        }
        let spent = product(&left, &right, -1);
        if spent.dims == TIME {
            return Some(spent);
        }
        let total = product(&left, &right, 1);
        return (total.dims == TIME || total.dims == MONEY).then_some(total);
    }
    let sign = if operator == Operator::Divide { -1 } else { 1 };
    Some(product(&left, &right, sign))
}

/// The value of `q` as a plain whole number small enough to be exact.
fn whole(q: &Quantity) -> Option<u64> {
    let exact = q.dims == 0 && (0.0..=1.0e15).contains(&q.value) && q.value.fract() == 0.0;
    exact.then_some(q.value as u64)
}

fn factorial(n: f64) -> Option<f64> {
    if !(0.0..=170.0).contains(&n) || n.fract() != 0.0 {
        return None;
    }
    Some((2..=n as u32).fold(1.0, |out, i| out * f64::from(i)))
}

/// Applies a function that takes several arguments. The answer has the first one's unit.
fn gathered(name: &str, list: &[Quantity]) -> Option<Quantity> {
    let mut out = list.first()?.clone();
    if name == "round" {
        let places = match list {
            [_] => 0.0,
            [_, places] => places.value,
            _ => return None,
        };
        let step = 10.0_f64.powf(places);
        out.value = (out.value * step).round() / step;
        return Some(out);
    }
    if list.len() < 2 || list.iter().any(|item| item.dims != out.dims) {
        return None;
    }
    let mut values: Vec<f64> = list
        .iter()
        .map(|item| {
            if item.dims == 0 {
                item.value
            } else {
                item.value * scale_of(item) / scale_of(&out)
            }
        })
        .collect();
    let total = values.iter().fold(0.0, |total, value| total + value);
    match name {
        "sum" => out.value = total,
        "average" | "avg" | "mean" => out.value = total / values.len() as f64,
        "min" | "max" => {
            for value in values {
                if (name == "min" && value < out.value) || (name == "max" && value > out.value) {
                    out.value = value;
                }
            }
        }
        "median" => {
            values.sort_by(f64::total_cmp);
            let half = values.len() / 2;
            out.value = if values.len() % 2 == 1 {
                values[half]
            } else {
                (values[half - 1] + values[half]) / 2.0
            };
        }
        _ => {
            let mut found = whole(&out)?;
            for item in list {
                let other = whole(item)?;
                let common = common_divisor(found, other);
                if common == 0 {
                    return None;
                }
                found = if name == "gcd" {
                    common
                } else {
                    (found / common).checked_mul(other)?
                };
            }
            return Some(number(found as f64));
        }
    }
    Some(out)
}

fn common_divisor(mut a: u64, mut b: u64) -> u64 {
    while b != 0 {
        (a, b) = (b, a % b);
    }
    a
}

pub(crate) fn function_name(word: &str) -> bool {
    among(
        word,
        "sqrt cbrt sin cos tan asin acos atan sinh cosh tanh ln log exp abs floor ceil factorial \
         min max sum average avg mean median gcd lcm round",
    )
}

/// Works out lower-case `text`, reading "pound" and the like as money first and weight second.
pub(crate) fn solve(text: &str, rates: &Rates) -> Option<Solution> {
    if text.is_empty() || text.len() > MAX_TEXT {
        return None;
    }
    let formula = Formula::new(text, rates);
    formula
        .clone()
        .attempt()
        .or_else(|| formula.with_money(false).attempt())
}

/// `n` in `base`, from 2 to 36, with its usual prefix.
fn in_base(n: u64, base: u64) -> String {
    const DIGITS: &[u8; 36] = b"0123456789abcdefghijklmnopqrstuvwxyz";
    let mut digits = Vec::new();
    let mut left = n;
    loop {
        digits.push(char::from(DIGITS[(left % base) as usize]));
        left /= base;
        if left == 0 {
            break;
        }
    }
    let prefix = match base {
        16 => "0x",
        2 => "0b",
        8 => "0o",
        _ => "",
    };
    prefix.chars().chain(digits.into_iter().rev()).collect()
}

fn as_fraction(value: f64) -> String {
    let size = value.abs();
    let lead = size.floor();
    let sign = if value < 0.0 { "-" } else { "" };
    for under in 1..=1000_u32 {
        let top = (size - lead) * f64::from(under);
        if (top - top.round()).abs() > 1.0e-7 {
            continue;
        }
        let over = top.round() as u64;
        let whole = lead as u64;
        return if over == 0 {
            format!("{sign}{whole}")
        } else if lead == 0.0 {
            format!("{sign}{over}/{under}")
        } else {
            format!("{sign}{whole} {over}/{under}")
        };
    }
    trimmed(value, 6)
}

pub(crate) fn counted(n: u64, name: &str) -> String {
    format!("{n} {name}{}", if n == 1 { "" } else { "s" })
}

/// Spells out `seconds` with its three largest units.
pub(crate) fn timespan(seconds: f64) -> String {
    if seconds < 1.0 {
        return format!("{} seconds", trimmed(seconds, 6));
    }
    let mut left = seconds.round() as u64;
    let mut parts = Vec::new();
    for (size, name) in [
        (604_800, "week"),
        (86_400, "day"),
        (3_600, "hour"),
        (60, "minute"),
        (1, "second"),
    ] {
        let n = left / size;
        if n == 0 || parts.len() == 3 {
            continue;
        }
        parts.push(counted(n, name));
        left -= n * size;
    }
    parts.join(" ")
}

/// `value` with exactly `places` decimals, rounding an exact half away from zero.
pub(crate) fn fixed(value: f64, places: usize) -> String {
    let mut text = format!("{value:.places$}");
    let scaled = value * 2.0_f64.powi(places as i32 + 1);
    if scaled.fract() != 0.0 {
        return text;
    }
    // `format!` rounds an exact half to even. Where that went down, the last digit is even, so
    // adding one to it never carries.
    let exact = format!("{value:.*}", places + 1);
    if exact.ends_with('5')
        && exact.starts_with(&text)
        && let Some(digit) = text.pop()
    {
        text.push(char::from(digit as u8 + 1));
    }
    text
}

/// `value` with at most `places` decimals, or in full when it is too large or small for that.
pub(crate) fn trimmed(value: f64, places: usize) -> String {
    let size = value.abs();
    if size > 1.0e15 || (size != 0.0 && size < 1.0e-8) {
        return format!("{value:?}");
    }
    let text = fixed(value, places);
    if text.contains('.') {
        text.trim_end_matches('0').trim_end_matches('.').to_owned()
    } else {
        text
    }
}

/// The value of a plain sum, or nothing when `query` is not one or already is its own answer.
#[cfg_attr(
    not(test),
    expect(dead_code, reason = "the app reaches sums through `answer`")
)]
pub(crate) fn calculate(query: &str) -> String {
    if query.len() > MAX_TEXT {
        return String::new();
    }
    let query = query.trim_ascii();
    let text = lower(query);
    if among(&text, "e pi π") {
        return String::new();
    }
    let rates = Rates::default();
    let mut f = Formula::new(&text, &rates);
    match f.expression(0, 0) {
        Some(q) if f.peek().is_none() && q.dims == 0 && q.value.is_finite() => {
            let result = trimmed(plainly(q).value, 10);
            if result == query {
                String::new()
            } else {
                result
            }
        }
        _ => String::new(),
    }
}

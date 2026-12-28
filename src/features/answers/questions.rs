//! Answers to questions typed in ordinary words: sums, units, dates and clocks elsewhere.

use std::{fs, path::Path};

use crate::{
    app::{native, state::State},
    features::answers::{
        calculator::{
            Formula, Solution, counted, fixed, function_name, solve, timespan, trimmed, word_end,
        },
        conversions::{Rates, conversion_text},
        dates::{
            Stamp, add_months, among, clock_text, day_date, edge, long_date, long_gap, parse_date,
            relative_day, short_date, small_number, span_of, week_number, week_start, weekday_of,
            when, workdays_between,
        },
        units::{
            LENGTH, MONEY, Quantity, TIME, currency, into_unit, physical_unit, product, rate,
            scale_of, symbol, unit_name,
        },
    },
    search::{
        catalog::{Kind, Row},
        ranking::lower,
    },
};

/// Longest query, in bytes, that is worth reading as a question.
const MAX_QUERY: usize = 256;
/// What the native zone lookup adds to an offset, because it answers zero for an unknown zone.
const ZONE_BIAS: i64 = 100_000;

/// A place the query mentions, with its offset from UTC in seconds. The local zone has no `key`.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub(crate) struct Zone {
    pub(crate) key: String,
    pub(crate) label: String,
    pub(crate) offset: i64,
    pub(crate) short: String,
}

/// The time a question is asked, in seconds since 1970. Zero means the clock is not known.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub(crate) struct Moment {
    pub(crate) now: i64,
    pub(crate) offset: i64,
    pub(crate) short: String,
    pub(crate) zones: Vec<Zone>,
}

impl Moment {
    fn here(&self) -> Zone {
        Zone {
            label: "Local Time".to_owned(),
            offset: self.offset,
            short: self.short.clone(),
            ..Zone::default()
        }
    }

    /// The time now in a zone `offset` seconds east of UTC.
    fn stamp(&self, offset: i64) -> Stamp {
        stamp_at(self.now + offset)
    }
}

/// The question and its answer side by side, each with a note below it.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub(crate) struct Card {
    pub(crate) left: String,
    pub(crate) left_note: String,
    pub(crate) right: String,
    pub(crate) right_note: String,
}

/// What follows the first of `prefixes` that starts `text`, without the spaces around it.
pub(crate) fn after<'a>(text: &'a str, prefixes: &[&str]) -> Option<&'a str> {
    prefixes
        .iter()
        .find_map(|prefix| text.strip_prefix(prefix).filter(|rest| !rest.is_empty()))
        .map(str::trim_ascii)
}

/// Splits `text` around the first of `words` that has something on both sides.
fn split_any<'a>(text: &'a str, words: &[&str]) -> Option<(&'a str, &'a str)> {
    words.iter().find_map(|word| {
        let (before, rest) = text.split_once(word)?;
        let (before, rest) = (before.trim_ascii(), rest.trim_ascii());
        (!before.is_empty() && !rest.is_empty()).then_some((before, rest))
    })
}

/// `text` with every run of ASCII whitespace as one space.
fn single_spaced(text: &str) -> String {
    let words: Vec<&str> = text.split_ascii_whitespace().collect();
    words.join(" ")
}

/// `query` in lower case without its question mark and polite openings.
pub(crate) fn plain(query: &str) -> String {
    let text = single_spaced(&lower(query).replace(['’', '‘'], "'"));
    let mut q = text.as_str();
    while let Some(rest) = q.strip_suffix(['?', '!', '=']) {
        let factorial =
            q.ends_with('!') && (!q.contains(' ') || rest.ends_with(|c: char| c.is_ascii_digit()));
        if factorial {
            break;
        }
        q = rest.trim_ascii();
    }
    let openings = [
        "hey ",
        "hi ",
        "so ",
        "ok ",
        "please ",
        "can you ",
        "could you ",
        "do you know ",
        "i want to know ",
        "i need to know ",
        "tell me ",
        "show me ",
        "give me ",
        "calculate ",
        "compute ",
        "work out ",
        "figure out ",
        "convert ",
        "what is ",
        "what's ",
        "whats ",
        "what are ",
        "what was ",
        "what were ",
        "how much is ",
        "how much are ",
        "how much would ",
        "how much ",
        "how many ",
        "how long is it ",
        "how long ",
        "is ",
        "are ",
        "the ",
        "beregn ",
        "omregn ",
        "hvad er ",
        "hvad bliver ",
        "hvor meget er ",
        "hvor mange ",
        "hvor meget ",
        "hvor lang tid er der ",
        "hvor længe er der ",
    ];
    while let Some(rest) = after(q, &openings) {
        q = rest;
    }
    for tail in [
        " please",
        " right now",
        " now",
        " currently",
        " equal to",
        " equals",
        " be",
        " nu",
        " tak",
    ] {
        if q.ends_with(" from now") {
            break;
        }
        if let Some(rest) = q.strip_suffix(tail).filter(|rest| !rest.is_empty()) {
            q = rest.trim_ascii();
        }
    }
    q.to_owned()
}

fn count_word(word: &str) -> Option<i64> {
    Some(match word {
        "zero" => 0,
        "one" => 1,
        "two" => 2,
        "three" => 3,
        "four" => 4,
        "five" => 5,
        "six" => 6,
        "seven" => 7,
        "eight" => 8,
        "nine" => 9,
        "ten" => 10,
        "eleven" => 11,
        "twelve" => 12,
        "thirteen" => 13,
        "fourteen" => 14,
        "fifteen" => 15,
        "sixteen" => 16,
        "seventeen" => 17,
        "eighteen" => 18,
        "nineteen" => 19,
        "twenty" => 20,
        "thirty" => 30,
        "forty" => 40,
        "fifty" => 50,
        "sixty" => 60,
        "seventy" => 70,
        "eighty" => 80,
        "ninety" => 90,
        _ => return None,
    })
}

/// The value of a number word, or of two joined by a hyphen such as "twenty-five".
fn spoken_number(word: &str) -> Option<i64> {
    if let Some((tens, ones)) = word.split_once('-')
        && let (Some(tens), Some(ones)) = (count_word(tens), count_word(ones))
        && tens >= 20
        && ones > 0
    {
        return Some(tens + ones);
    }
    count_word(word)
}

/// `text` with number words as digits and spoken arithmetic as symbols.
pub(crate) fn spoken(text: &str) -> String {
    let dash = if text.contains(" - ") { " - " } else { "-" };
    let text = text.replace('-', " - ").replace(" - ", dash);
    let mut words: Vec<String> = Vec::new();
    let mut total: Option<i64> = None;
    for word in text.split_ascii_whitespace() {
        if let Some(value) = spoken_number(word) {
            total = Some(match total {
                None => value,
                Some(so_far) if so_far % 100 == 0 || (so_far % 10 == 0 && value < 10) => {
                    so_far.saturating_add(value)
                }
                Some(so_far) => so_far.saturating_mul(100).saturating_add(value),
            });
            continue;
        }
        if let Some(so_far) = total {
            if so_far > 0 && word == "hundred" {
                total = Some(so_far.saturating_mul(100));
                continue;
            }
            if so_far >= 100 && word == "and" {
                continue;
            }
            words.push(so_far.to_string());
            total = None;
        }
        if !matches!(word, "a" | "an" | "the") {
            words.push(word.to_owned());
        }
    }
    words.extend(total.map(|total| total.to_string()));
    let swaps = [
        (" multiplied by ", " * "),
        (" divided by ", " / "),
        (" to power of ", " ^ "),
        (" raised to ", " ^ "),
        (" opløftet i ", " ^ "),
        (" power ", " ^ "),
        (" divideret med ", " / "),
        (" delt med ", " / "),
        (" gange ", " * "),
        (" times ", " * "),
        (" plus ", " + "),
        (" minus ", " - "),
        (" squared ", " ^2 "),
        (" cubed ", " ^3 "),
        (" percentage ", " % "),
        (" per cent", " %"),
        (" percent", " %"),
        (" procent", " %"),
        (" pct", " %"),
        (" square root of ", " sqrt "),
        (" kvadratroden af ", " sqrt "),
        (" cube root of ", " cbrt "),
        (" halvdelen af ", " 0.5 * "),
        (" half of ", " 0.5 * "),
        (" half ", " 0.5 "),
        (" third of ", " (1/3) * "),
        (" quarter of ", " 0.25 * "),
        (" double ", " 2 * "),
        (" twice ", " 2 * "),
        (" triple ", " 3 * "),
        (" dozen ", " 12 "),
        (" speed of light ", " 299792458 m/s "),
        (" ceiling ", " ceil "),
        (" into ", " to "),
        (" % af ", " % of "),
    ];
    let q = swaps
        .iter()
        .fold(format!(" {} ", words.join(" ")), |q, (from, to)| {
            q.replace(from, to)
        });
    q.trim_ascii().to_owned()
}

/// `text` without the words that only describe what is being split.
fn quiet(text: &str) -> String {
    let words: Vec<&str> = text
        .split_ascii_whitespace()
        .filter(|word| {
            !among(
                word,
                "dinner lunch breakfast bill meal check receipt restaurant regning regningen \
                 people persons person friends of us ways each equally evenly personer venner",
            )
        })
        .collect();
    words.join(" ")
}

fn percent_pair<'a>(q: &'a str, words: &[&str]) -> Option<(&'a str, &'a str)> {
    split_any(q, words).filter(|(share, _)| share.ends_with('%'))
}

/// Turns a sentence about shares, taxes, growth or units into a formula and a name for its result.
fn rewritten(q: &str) -> Option<(String, String)> {
    let named = |formula: String, name: &str| Some((formula, name.to_owned()));
    if let Some(rest) = after(q, &["split ", "divide ", "share ", "del "]) {
        let whole = quiet(rest);
        let mut body = whole.as_str();
        let mut extra = "";
        if let Some((before, more)) =
            split_any(body, &[" with ", " plus ", " + ", " and ", " med "])
            && after(more, &["tip "]).is_none()
            && more.ends_with("% tip")
        {
            extra = more[..more.len() - " tip".len()].trim_ascii();
            body = before;
        }
        let between = [
            " between ",
            " among ",
            " by ",
            " across ",
            " mellem ",
            " to ",
            " med ",
            " with ",
        ];
        if let Some((amount, heads)) = split_any(body, &between) {
            let formula = if extra.is_empty() {
                format!("({amount}) / ({heads})")
            } else {
                format!("(({amount}) + {extra}) / ({heads})")
            };
            return named(formula, "Each");
        }
    }
    let shared = [
        " split between ",
        " split by ",
        " divided between ",
        " divided among ",
        " shared by ",
        " shared between ",
        " delt mellem ",
        " split ",
    ];
    if let Some((amount, heads)) = split_any(q, &shared) {
        let base = quiet(amount);
        let base = rewritten(&base).map_or(base, |(inner, _)| inner);
        return named(format!("({base}) / ({})", quiet(heads)), "Each");
    }
    if let Some((share, amount)) =
        percent_pair(q, &[" off on ", " off ", " discount on ", " rabat på "])
    {
        return named(format!("({amount}) - {share}"), "After Discount");
    }
    let added = [
        " tip on ",
        " vat on ",
        " tax on ",
        " moms på ",
        " drikkepenge på ",
        " on top of ",
    ];
    if let Some((share, amount)) = percent_pair(q, &added) {
        return named(format!("({}) + {share}", quiet(amount)), "Total");
    }
    if let Some((share, amount)) = percent_pair(q, &[" vat in ", " tax in ", " moms i "]) {
        return named(
            format!("({amount}) - ({amount}) / (1 + {share})"),
            "Tax Included",
        );
    }
    if let Some((share, amount)) =
        percent_pair(q, &[" increase from ", " increase on ", " more than "])
    {
        return named(format!("({amount}) + {share}"), "Increased");
    }
    if let Some((share, amount)) =
        percent_pair(q, &[" decrease from ", " decrease on ", " less than "])
    {
        return named(format!("({amount}) - {share}"), "Decreased");
    }
    for tail in ["% tip", "% vat", "% tax", "% moms"] {
        let Some(rest) = q.strip_suffix(tail) else {
            continue;
        };
        let cut = &q[..=rest.len()];
        let with = [
            " with ",
            " plus ",
            " + ",
            " and ",
            " incl ",
            " including ",
            " med ",
        ];
        if let Some((amount, share)) = split_any(cut, &with) {
            return named(format!("({}) + {share}", quiet(amount)), "Total");
        }
    }
    for tail in [
        " med moms",
        " inkl moms",
        " inkl. moms",
        " inklusive moms",
        " + moms",
    ] {
        if let Some(amount) = q.strip_suffix(tail) {
            return named(format!("({amount}) + 25%"), "With 25% Moms");
        }
    }
    for tail in [
        " uden moms",
        " ex moms",
        " ex. moms",
        " ekskl moms",
        " ekskl. moms",
        " minus moms",
        " - moms",
    ] {
        if let Some(amount) = q.strip_suffix(tail) {
            return named(format!("({amount}) / 1.25"), "Without 25% Moms");
        }
    }
    let percentage =
        |part: &str, whole: &str| named(format!("({part}) / ({whole}) to %"), "Percentage");
    if let Some(rest) = after(q, &["what % of ", "% of ", "% is "]) {
        if let Some((whole, part)) = split_any(rest, &[" is ", " er "]) {
            return percentage(part, whole);
        }
        if q.contains("% is ")
            && let Some((part, whole)) = split_any(rest, &[" of ", " out of ", " af "])
        {
            return percentage(part, whole);
        }
    }
    if let Some(rest) = after(q, &["what % is ", "hvor mange % er "])
        && let Some((part, whole)) = split_any(rest, &[" out of ", " of ", " ud af ", " af "])
    {
        return percentage(part, whole);
    }
    let of_what = [
        " as % of ",
        " is what % of ",
        " in % of ",
        " er hvor mange % af ",
    ];
    if let Some((part, whole)) = split_any(q, &of_what) {
        return percentage(part, whole);
    }
    let changes = [
        "% change from ",
        "% increase from ",
        "% decrease from ",
        "% difference between ",
        "change from ",
        "increase from ",
    ];
    if let Some(rest) = after(q, &changes)
        && let Some((from, to)) = split_any(rest, &[" to ", " and "])
    {
        return named(format!("(({to}) - ({from})) / ({from}) to %"), "Change");
    }
    let instruction =
        |verbs: &[&str], words: &[&str]| after(q, verbs).and_then(|rest| split_any(rest, words));
    if let Some((amount, share)) = instruction(&["increase ", "raise "], &[" by "]) {
        return named(format!("({amount}) + {share}"), "Increased");
    }
    if let Some((amount, share)) = instruction(&["decrease ", "reduce ", "lower "], &[" by "]) {
        return named(format!("({amount}) - {share}"), "Decreased");
    }
    if let Some((a, b)) = instruction(&["add "], &[" to ", " and "]) {
        return named(format!("({b}) + ({a})"), "Sum");
    }
    if let Some((a, b)) = instruction(&["subtract ", "take ", "træk "], &[" from ", " fra "]) {
        return named(format!("({b}) - ({a})"), "Difference");
    }
    if let Some((a, b)) = instruction(
        &["multiply ", "product of ", "gang "],
        &[" by ", " with ", " and ", " med "],
    ) {
        return named(format!("({a}) * ({b})"), "Product");
    }
    if let Some((a, b)) = instruction(&["divider "], &[" med "]) {
        return named(format!("({a}) / ({b})"), "Quotient");
    }
    if let Some((a, b)) = instruction(&["difference between "], &[" and "]) {
        return named(format!("abs(({b}) - ({a}))"), "Difference");
    }
    if let Some(found) = compounded(q) {
        return Some(found);
    }
    let asks = [
        " are there in ",
        " are in ",
        " is in ",
        " er der i ",
        " er der på ",
        " is ",
        " are ",
        " er ",
    ];
    let (wanted, amount) = split_any(q, &asks)?;
    named(format!("{amount} to {wanted}"), "")
}

/// Reads savings and loans such as "1000 at 5% for 10 years".
fn compounded(q: &str) -> Option<(String, String)> {
    let mut growth = q
        .replace(" compounded", "")
        .replace(" interest", "")
        .replace(" annually", "")
        .replace(" yearly", "")
        .replace(" invested at ", " at ")
        .replace(" with ", " at ");
    let monthly = growth.ends_with(" monthly");
    if monthly {
        growth.truncate(growth.len() - " monthly".len());
    }
    if let Some((amount, rest)) = split_any(&growth, &[" after "])
        && let Some((years, share)) = split_any(rest, &[" at "])
    {
        growth = format!("{amount} at {share} for {years}");
    }
    let (amount, rest) = split_any(&growth, &[" at "])?;
    let (share, years) = split_any(rest, &[" for ", " over ", " after "])?;
    if !share.ends_with('%') || !years.contains("year") {
        return None;
    }
    let n = years.split_ascii_whitespace().next()?;
    let formula = if monthly {
        format!("({amount}) * (1 + ({share}) / 12) ^ (12 * {n})")
    } else {
        format!("({amount}) * (1 + ({share})) ^ {n}")
    };
    Some((formula, format!("After {n} Years")))
}

/// `text` with commas between thousands, when it is a plain number.
fn grouped(text: &str) -> String {
    let start = usize::from(text.starts_with('-'));
    let digits = text[start..].bytes().take_while(u8::is_ascii_digit).count();
    let end = start + digits;
    if !text[end..].is_empty() && !text[end..].starts_with('.') {
        return text.to_owned();
    }
    let mut out = String::with_capacity(text.len() + digits / 3);
    out.push_str(&text[..start]);
    for (i, digit) in text[start..end].chars().enumerate() {
        if i > 0 && (digits - i).is_multiple_of(3) {
            out.push(',');
        }
        out.push(digit);
    }
    out.push_str(&text[end..]);
    out
}

/// A quantity as a card shows it, with grouped digits and currency signs.
fn pretty(q: &Quantity) -> String {
    let size = q.value.abs();
    if q.dims == MONEY
        && let [part] = q.parts.as_slice()
    {
        let code = part.symbol.as_str();
        let amount = if size != 0.0 && size < 0.01 {
            trimmed(q.value, 6)
        } else if q.value.fract() == 0.0 || code == "JPY" || code == "KRW" {
            grouped(&fixed(q.value, 0))
        } else {
            grouped(&fixed(q.value, 2))
        };
        return match code {
            "USD" => format!("${amount}"),
            "EUR" => format!("€{amount}"),
            "GBP" => format!("£{amount}"),
            "JPY" => format!("¥{amount}"),
            "DKK" | "SEK" | "NOK" => format!("{amount} kr"),
            _ => format!("{amount} {code}"),
        };
    }
    let places = if size >= 1000.0 || (size >= 0.01 && has_money(q)) {
        2
    } else if size >= 1.0 {
        4
    } else {
        8
    };
    let amount = grouped(&trimmed(q.value, places));
    if q.percent {
        return format!("{amount}%");
    }
    if q.dims == 0 {
        return amount;
    }
    let name = symbol(q);
    let shown = match name.as_str() {
        "d" => "day",
        "wk" => "week",
        "h" => "hour",
        _ => return format!("{amount} {name}"),
    };
    format!("{amount} {shown}{}", if q.value == 1.0 { "" } else { "s" })
}

fn has_money(q: &Quantity) -> bool {
    q.parts.iter().any(|part| part.dims == MONEY)
}

fn in_words(n: u64) -> String {
    const SMALL: [&str; 20] = [
        "Zero",
        "One",
        "Two",
        "Three",
        "Four",
        "Five",
        "Six",
        "Seven",
        "Eight",
        "Nine",
        "Ten",
        "Eleven",
        "Twelve",
        "Thirteen",
        "Fourteen",
        "Fifteen",
        "Sixteen",
        "Seventeen",
        "Eighteen",
        "Nineteen",
    ];
    const TENS: [&str; 10] = [
        "", "", "Twenty", "Thirty", "Forty", "Fifty", "Sixty", "Seventy", "Eighty", "Ninety",
    ];
    if n < 20 {
        return SMALL[n as usize].to_owned();
    }
    if n < 100 {
        let tens = TENS[(n / 10) as usize];
        return match n % 10 {
            0 => tens.to_owned(),
            ones => format!("{tens}-{}", SMALL[ones as usize]),
        };
    }
    let (size, name) = match n {
        1_000_000_000_000.. => (1_000_000_000_000, "Trillion"),
        1_000_000_000.. => (1_000_000_000, "Billion"),
        1_000_000.. => (1_000_000, "Million"),
        1_000.. => (1_000, "Thousand"),
        _ => (100, "Hundred"),
    };
    let head = format!("{} {name}", in_words(n / size));
    match n % size {
        0 => head,
        rest => format!("{head} {}", in_words(rest)),
    }
}

/// The note below a result: its unit, its name in words, or the day its rates are from.
fn result_note(q: &Quantity, rates: &Rates, traded: bool) -> String {
    if q.percent {
        return "Percentage".to_owned();
    }
    if q.dims == 0 {
        if (0.0..1.0e12).contains(&q.value) && q.value.fract() == 0.0 {
            let words = in_words(q.value as u64);
            if words.len() <= 44 {
                return words;
            }
        }
        return "Result".to_owned();
    }
    let name = unit_name(&symbol(q));
    if q.dims != MONEY || !traded {
        return if name.is_empty() { "Result" } else { name }.to_owned();
    }
    match parse_date(&rates.date) {
        Some(date) => format!("{name} · ECB {} {}", date.day, date.short_month()),
        None => name.to_owned(),
    }
}

fn answer_row(title: &str, copy: &str, card: Card, icon: &str) -> Row {
    Row {
        id: copy.to_owned(),
        title: title.to_owned(),
        subtitle: card.left.clone(),
        kind: Kind::Copy,
        icon: icon.to_owned(),
        group: "Calculator".to_owned(),
        card,
        actions: [
            "Copy Answer",
            "Put Answer in Search Bar",
            "Copy Question and Answer",
        ]
        .map(str::to_owned)
        .to_vec(),
        ..Row::default()
    }
}

fn dated(card: Card) -> Option<Row> {
    let title = card.right.clone();
    Some(answer_row(&title, &title, card, "clock"))
}

/// The part of `query` that `q` was read from, as the person wrote it.
fn asked(query: &str, q: &str) -> String {
    let text = single_spaced(query);
    let low = lower(&text);
    low.find(q)
        .filter(|_| low.len() == text.len())
        .and_then(|at| text.get(at..at + q.len()))
        .unwrap_or(q)
        .to_owned()
}

fn math_answer(query: &str, rates: &Rates) -> Option<Row> {
    let q = plain(query);
    let tidy = conversion_text(&spoken(&q));
    let lowered = lower(query);
    let mut label = String::new();
    let mut found = solve(&tidy, rates);
    let wanted = [
        " are there in ",
        " are in ",
        " is in ",
        " er der i ",
        " er der på ",
        " in ",
        " på ",
    ];
    if (lowered.contains("how many ") || lowered.contains("hvor mange "))
        && let Some((wanted, amount)) = split_any(&tidy, &wanted)
    {
        found = solve(&format!("{amount} to {wanted}"), rates);
    }
    let rewrite = rewritten(&tidy);
    if found.is_none() || rewrite.as_ref().is_some_and(|(_, name)| name == "Each") {
        let Some((formula, name)) = rewrite else {
            return pace_answer(&tidy, query, &q);
        };
        label = name;
        found = solve(&conversion_text(&formula), rates);
        if found.is_none() {
            let (inner, more) = rewritten(&formula)?;
            label = more;
            found = solve(&inner, rates);
        }
    }
    let mut solution = found?;
    let simple = operand_only(&tidy, rates);
    if !solution.converted && simple {
        if solution.result.dims == 0 || solution.result.dims == TIME {
            return None;
        }
        solution = Solution {
            source: Some(solution.result.clone()),
            converted: true,
            ..Solution::new(counterpart(&solution.result, rates)?)
        };
    }
    let Solution {
        result,
        source,
        text,
        converted,
    } = solution;
    let exact = text.is_empty();
    let mut amount = if !exact {
        text
    } else if has_money(&result) && (result.value == 0.0 || result.value.abs() >= 0.01) {
        fixed(result.value, 2)
    } else {
        trimmed(result.value, if result.dims == 0 { 10 } else { 8 })
    };
    let mut title = amount.clone();
    let mut right = amount.clone();
    let mut note = "Result".to_owned();
    if exact {
        if result.percent {
            title.push('%');
        } else if result.dims != 0 {
            title = format!("{amount} {}", symbol(&result));
        }
        right = pretty(&result);
        note = result_note(&result, rates, converted);
    }
    if result.dims == TIME && !converted {
        note = format!(
            "{} {}",
            grouped(&trimmed(result.value, 2)),
            unit_name(&symbol(&result))
        );
        right = timespan(result.value * scale_of(&result));
        title.clone_from(&right);
        amount.clone_from(&right);
    }
    if title == lower(query.trim_ascii()) {
        return None;
    }
    let mut left = asked(query, &q);
    let mut left_note = if label.is_empty() {
        "Expression".to_owned()
    } else {
        label.clone()
    };
    if let Some(source) = source
        && source.parts.len() <= 2
        && simple
        && exact
    {
        left = pretty(&source);
        left_note = unit_name(&symbol(&source)).to_owned();
    }
    if tidy.contains('%') && label.is_empty() {
        left_note = "Percentage".to_owned();
    }
    let card = Card {
        left,
        left_note,
        right,
        right_note: note,
    };
    Some(answer_row(&title, &amount, card, "calculator"))
}

/// Whether `text` is one amount, with or without a unit to convert it to.
fn operand_only(text: &str, rates: &Rates) -> bool {
    if text.starts_with(['(', '-']) || function_name(&text[..word_end(text, 0)]) {
        return false;
    }
    [true, false].into_iter().any(|money| {
        let mut f = Formula::new(text, rates).with_money(money);
        f.operand(0).is_some_and(|q| {
            f.peek().is_none() || (q.dims != 0 && among(f.word_at(), "to in into as til i"))
        })
    })
}

/// `q` in the unit people most often want next, such as kilometers for miles.
fn counterpart(q: &Quantity, rates: &Rates) -> Option<Quantity> {
    let unit = match symbol(q).as_str() {
        "mi" => physical_unit("km"),
        "km" => physical_unit("mi"),
        "ft" => physical_unit("m"),
        "m" => physical_unit("ft"),
        "in" => physical_unit("cm"),
        "cm" => physical_unit("in"),
        "yd" => physical_unit("m"),
        "lb" => physical_unit("kg"),
        "kg" => physical_unit("lb"),
        "oz" => physical_unit("g"),
        "g" => physical_unit("oz"),
        "°F" => physical_unit("c"),
        "°C" => physical_unit("f"),
        "mph" => physical_unit("km/h"),
        "km/h" => physical_unit("mph"),
        "US gal" => physical_unit("l"),
        "L" => physical_unit("gallon"),
        "ft²" => physical_unit("sqm"),
        "m²" => physical_unit("sqft"),
        "kcal" => physical_unit("kj"),
        "DKK" => currency("eur", rates),
        _ if q.dims == MONEY && q.parts.len() == 1 => currency("dkk", rates),
        _ => None,
    };
    into_unit(q, &unit?)
}

/// Reads a distance and a time as a speed and a running pace, as in "5 km in 27 minutes".
fn pace_answer(text: &str, query: &str, q: &str) -> Option<Row> {
    let (a, b) = split_any(text, &[" in ", " på "])?;
    let rates = Rates::default();
    let way = solve(a, &rates)?.result;
    let spent = solve(b, &rates)?.result;
    if way.dims != LENGTH || spent.dims != TIME || spent.value <= 0.0 {
        return None;
    }
    let result = into_unit(&product(&way, &spent, -1), &rate("km", "h")?)?;
    let seconds = (3600.0 / result.value).round() as i64;
    let title = format!("{} km/h", trimmed(result.value, 2));
    let tail = seconds % 60;
    let zero = if tail < 10 { "0" } else { "" };
    let card = Card {
        left: asked(query, q),
        left_note: "Average Speed".to_owned(),
        right: title.clone(),
        right_note: format!("{}:{zero}{tail} min/km", seconds / 60),
    };
    Some(answer_row(&title, &title, card, "calculator"))
}

fn find_zone(text: &str, moment: &Moment) -> Option<Zone> {
    let name = text.trim_ascii();
    if matches!(
        name,
        "here" | "me" | "my time" | "local time" | "my time zone" | "her"
    ) {
        return Some(moment.here());
    }
    let name = name.strip_suffix(" time").map_or(name, str::trim_ascii);
    let name = after(name, &["the "]).unwrap_or(name);
    moment.zones.iter().find(|zone| zone.key == name).cloned()
}

fn zone_note(zone: &Zone) -> String {
    if zone.short.is_empty() || zone.label == zone.short {
        zone.label.clone()
    } else {
        format!("{} · {}", zone.label, zone.short)
    }
}

fn gap_text(gap: i64) -> String {
    if gap == 0 {
        return "Same time".to_owned();
    }
    let hours = trimmed(gap.abs() as f64 / 3600.0, 2);
    let unit = if hours == "1" { "hour" } else { "hours" };
    let side = if gap > 0 { "ahead" } else { "behind" };
    format!("{hours} {unit} {side}")
}

/// Names `day` relative to `today`, or nothing when they are the same.
fn day_note(day: i64, today: i64) -> String {
    if day == today {
        String::new()
    } else {
        format!(" · {}", relative_day(day, today))
    }
}

fn stamp_at(seconds: i64) -> Stamp {
    Stamp {
        day: seconds.div_euclid(86_400),
        minute: seconds.rem_euclid(86_400) / 60,
    }
}

/// Reads a time and the zone it is in, as in "9am in new york".
fn timed_place(text: &str, moment: &Moment) -> Option<(Stamp, Zone)> {
    if let Some(at) = when(text, moment.stamp(moment.offset), 0)
        && at.minute >= 0
    {
        return Some((at, moment.here()));
    }
    let words: Vec<&str> = text.split_ascii_whitespace().collect();
    (1..words.len()).rev().find_map(|i| {
        let place = words[i..].join(" ");
        let zone = find_zone(after(&place, &["in ", "i "]).unwrap_or(&place), moment)?;
        let at = when(&words[..i].join(" "), moment.stamp(zone.offset), 0)?;
        (at.minute >= 0).then_some((at, zone))
    })
}

fn zone_answer(q: &str, moment: &Moment) -> Option<Row> {
    if moment.zones.is_empty() && !q.contains("time") && !q.contains("klok") {
        return None;
    }
    let now = moment.stamp(moment.offset);
    let clock_in = |zone: &Zone| clock_text(moment.stamp(zone.offset).minute);
    if let Some((place, ahead)) = place_asked(q)
        && let Some(zone) = find_zone(place, moment)
    {
        let at = moment.stamp(ahead * 60 + zone.offset);
        let gap = if zone.key.is_empty() {
            String::new()
        } else {
            format!(" · {}", gap_text(zone.offset - moment.offset))
        };
        return dated(Card {
            right: clock_text(at.minute),
            left: if ahead == 0 {
                clock_text(now.minute)
            } else {
                format!("In {}", timespan(ahead as f64 * 60.0))
            },
            left_note: zone_note(&moment.here()),
            right_note: format!("{}{}{gap}", zone_note(&zone), day_note(at.day, now.day)),
        });
    }
    let pairs = [
        "time difference between ",
        "time diff between ",
        "difference between ",
        "hours between ",
        "time zone difference between ",
    ];
    if let Some(rest) = after(q, &pairs)
        && let Some((a, b)) = split_any(rest, &[" and ", " og "])
        && let Some(from) = find_zone(a, moment)
        && let Some(to) = find_zone(b, moment)
    {
        return dated(Card {
            right: gap_text(to.offset - from.offset),
            left: clock_in(&from),
            left_note: zone_note(&from),
            right_note: format!("{} in {}", clock_in(&to), zone_note(&to)),
        });
    }
    let differences = [
        "time difference to ",
        "time difference with ",
        "time difference in ",
        "time difference ",
        "time diff ",
        "diff ",
        "tidsforskel til ",
    ];
    if let Some(rest) = after(q, &differences)
        && let Some(to) = find_zone(rest, moment)
    {
        return dated(Card {
            right: gap_text(to.offset - moment.offset),
            left: clock_text(now.minute),
            left_note: "Local Time".to_owned(),
            right_note: format!("{} in {}", clock_in(&to), zone_note(&to)),
        });
    }
    if moment.zones.is_empty() {
        return None;
    }
    let text = after(q, &["what time is ", "time is ", "when is "]).unwrap_or(q);
    let (source, target) = [" in ", " to ", " i "]
        .into_iter()
        .find_map(|word| {
            let (before, place) = text.rsplit_once(word)?;
            Some((before.trim_ascii(), find_zone(place, moment)?))
        })
        .unwrap_or_else(|| (text, moment.here()));
    let (at, from) = timed_place(source, moment)?;
    if from.offset == target.offset && from.key == target.key {
        return None;
    }
    let to = stamp_at(at.day * 86_400 + at.minute * 60 - from.offset + target.offset);
    dated(Card {
        right: clock_text(to.minute),
        left: clock_text(at.minute),
        left_note: zone_note(&from),
        right_note: format!("{}{}", zone_note(&target), day_note(to.day, at.day)),
    })
}

/// The place whose clock `q` asks about and how many minutes from now.
fn place_asked(q: &str) -> Option<(&str, i64)> {
    let openings = [
        "time in ",
        "current time in ",
        "local time in ",
        "time is it in ",
        "what time is it in ",
        "what time in ",
        "klokken i ",
        "klokken er i ",
        "time is it now in ",
        "clock in ",
    ];
    let Some(place) = after(q, &openings).filter(|place| !place.is_empty()) else {
        let place = q.strip_suffix(" time").filter(|_| q.len() <= 48)?;
        return (!place.is_empty()).then_some((place, 0));
    };
    let split = split_any(place, &[" in ", " + ", " i "]);
    let first = split.map_or(place, |(first, _)| first);
    if let Some(by) = span_of(first) {
        return Some(if by.minutes != 0 && by.days == 0 {
            (split.map_or("here", |(_, rest)| rest), by.minutes)
        } else {
            (place, 0)
        });
    }
    Some(match split.map(|(_, rest)| span_of(rest)) {
        Some(Some(by)) => (first, by.minutes),
        _ => (place, 0),
    })
}

/// The time between two stamps, counted in the unit `name` asks for. `card` lacks its answer.
fn between(name: &str, from: Stamp, to: Stamp, card: Card) -> Option<Row> {
    let mut a = from;
    if a.minute < 0 && to.minute >= 0 {
        a.minute = 0;
    }
    let days = to.day - a.day;
    let clocked = a.minute >= 0 && to.minute >= 0;
    let minutes = days * 1440 + if clocked { to.minute - a.minute } else { 0 };
    if minutes < 0 || days > 4_000_000 {
        return None;
    }
    let mut card = card;
    card.right = match name {
        "weeks" | "week" | "uger" | "uge" => format!("{} weeks", trimmed(days as f64 / 7.0, 1)),
        "hours" | "hour" | "timer" => {
            format!("{} hours", grouped(&trimmed(minutes as f64 / 60.0, 1)))
        }
        "minutes" | "minute" | "minutter" => format!("{} minutes", grouped(&minutes.to_string())),
        "seconds" | "second" | "sekunder" => {
            format!("{} seconds", grouped(&(minutes * 60).to_string()))
        }
        "months" | "month" | "years" | "year" | "måneder" | "år" => long_gap(a.day, to.day),
        "workdays" | "weekdays" | "hverdage" | "arbejdsdage" => {
            counted(workdays_between(a.day, to.day) as u64, "workday")
        }
        _ if clocked && days < 2 && !among(name, "days day dage") => {
            if minutes == 0 {
                "Now".to_owned()
            } else {
                timespan(minutes as f64 * 60.0)
            }
        }
        _ => {
            if days >= 60 {
                card.right_note = format!("{} · {}", card.right_note, long_gap(a.day, to.day));
            }
            if days == 0 {
                "Today".to_owned()
            } else {
                counted(days as u64, "day")
            }
        }
    };
    dated(card)
}

/// Answers a question about today, a week number, an age, a countdown or any other date.
///
/// `left` is the question for the card, and `full` says that it was more than one word.
fn date_answer(q: &str, left: &str, now: Stamp, full: bool) -> Option<Row> {
    let today = now.day;
    let card = |right: String, left_note: String, right_note: String| {
        dated(Card {
            left: left.to_owned(),
            left_note,
            right,
            right_note,
        })
    };
    let week = |day: i64| format!("Week {}", week_number(day));
    if matches!(
        q,
        "time"
            | "klokken"
            | "now"
            | "nu"
            | "time is it"
            | "what time is it"
            | "what time"
            | "current time"
            | "local time"
    ) {
        return card(
            clock_text(now.minute),
            "Local Time".to_owned(),
            long_date(today),
        );
    }
    let day = today
        + if q.contains("tomorrow") || q.contains("i morgen") {
            1
        } else if q.contains("yesterday") {
            -1
        } else {
            0
        };
    match date_subject(q).as_str() {
        "current date"
        | "date is it"
        | "what date is it"
        | "what date is"
        | "what date"
        | "what day is it"
        | "what day is"
        | "what day"
        | "day is it"
        | "today"
        | "tomorrow"
        | "yesterday"
        | "idag"
        | "imorgen"
        | "hvilken dag er det"
        | "hvilken dato er det"
        | "datoen" => return card(long_date(day), relative_day(day, today), week(day)),
        "week number"
        | "current week"
        | "week is it"
        | "what week is it"
        | "what week"
        | "what week number is it"
        | "hvilken uge er det"
        | "ugenummer" => return card(week(day), relative_day(day, today), long_date(day)),
        _ => {}
    }
    if q == "date" && full {
        return card(long_date(today), "Today".to_owned(), week(today));
    }
    let weeks_of = [
        "week number of ",
        "week number for ",
        "week of ",
        "what week is ",
        "week is ",
    ];
    if let Some(at) = after(q, &weeks_of).and_then(|rest| when(rest, now, 0)) {
        return card(week(at.day), relative_day(at.day, today), long_date(at.day));
    }
    if let Some((start, year)) =
        after(q, &["week ", "uge "]).and_then(|rest| numbered_week(rest, day_date(today).year))
    {
        let (first, last) = (day_date(start), day_date(start + 6));
        return card(
            format!(
                "{} {} – {} {}",
                first.day,
                first.short_month(),
                last.day,
                last.short_month()
            ),
            year.to_string(),
            format!("Monday to Sunday · {}", relative_day(start, today)),
        );
    }
    if let Some((_, rest)) = split_any(&format!(" {q}"), &["born ", "født "]) {
        let date = after(rest, &["in ", "on ", "i ", "d. ", "den "]).unwrap_or(rest);
        if date.len() == 4
            && let Some(year) = small_number(date)
        {
            let age = i64::from(day_date(today).year) - year as i64;
            if (0..150).contains(&age) {
                let note = if age > 0 {
                    format!("{} before the birthday this year", age - 1)
                } else {
                    "This year".to_owned()
                };
                return card(format!("{age} years"), format!("Born {year}"), note);
            }
        }
        if let Some(at) = when(date, now, 0)
            && at.day <= today
        {
            let mut months = 0;
            while add_months(at.day, months + 12) <= today {
                months += 12;
            }
            return card(
                format!("{} years", months / 12),
                format!("Born {}", short_date(at.day)),
                long_gap(at.day, today),
            );
        }
    }
    if let Some(found) = countdown(q, left, now) {
        return found;
    }
    let openings = [
        "what day is ",
        "what day was ",
        "what day will ",
        "what date is ",
        "what date was ",
        "what weekday is ",
        "weekday of ",
        "day of week ",
        "date of ",
        "date ",
        "day is ",
        "when is ",
        "when was ",
        "hvilken dag er ",
        "hvilken dato er ",
        "hvornår er ",
    ];
    let target = after(q, &openings).unwrap_or(q);
    // A single word such as "may" is a search, not a date.
    q.split_ascii_whitespace().nth(1)?;
    let at = when(target, now, 0)?;
    if at.minute >= 0 {
        let note = if at.day == today {
            "Today".to_owned()
        } else {
            long_date(at.day)
        };
        return card(clock_text(at.minute), "Local Time".to_owned(), note);
    }
    card(long_date(at.day), relative_day(at.day, today), week(at.day))
}

/// `q` without the words that say which day it is about.
fn date_subject(q: &str) -> String {
    let subject = q
        .replace("tomorrow's ", "")
        .replace("yesterday's ", "")
        .replace("today's ", "")
        .replace("todays ", "");
    let mut text = subject.as_str();
    for word in [" today", " tomorrow", " yesterday", " i dag", " i morgen"] {
        text = text.strip_suffix(word).map_or(text, str::trim_ascii);
    }
    text.to_owned()
}

/// The first day and the year of a week such as "44 2026", in `this_year` unless it names one.
fn numbered_week(text: &str, this_year: i32) -> Option<(i64, i32)> {
    let text = text.replace(" of ", " ").replace(" in ", " ");
    let parts: Vec<&str> = text.split_ascii_whitespace().collect();
    let (week, year) = match parts.as_slice() {
        [week] => (week, this_year),
        [week, year] => (week, small_number(year)? as i32),
        _ => return None,
    };
    if !(1900..=9999).contains(&year) {
        return None;
    }
    let week = small_number(week).filter(|week| (1..=53).contains(week))? as i64;
    let start = week_start(week, year);
    (week_number(start) == week).then_some((start, year))
}

/// Reads the time left until, passed since or between dates.
///
/// The outer `None` means `q` asks for none of these. An inner one means it does but has no answer.
fn countdown(q: &str, left: &str, now: Stamp) -> Option<Option<Row>> {
    let today = now.day;
    let gap = |name: &str, from: Stamp, to: Stamp, left_note: &str, right_note: String| {
        let card = Card {
            left: left.to_owned(),
            left_note: left_note.to_owned(),
            right: String::new(),
            right_note,
        };
        Some(between(name, from, to, card))
    };
    let first = q.split_ascii_whitespace().next().unwrap_or("");
    let counts = among(
        first,
        "days day weeks week months years hours hour minutes seconds workdays weekdays nights \
         sleeps time dage uger måneder timer minutter hverdage arbejdsdage",
    );
    let (name, rest) = if counts {
        (first, q[first.len()..].trim_ascii())
    } else {
        ("", q)
    };
    let fillers = [
        "are there ",
        "are ",
        "is it ",
        "is there ",
        "er der ",
        "do i have ",
        "have passed ",
    ];
    let rest = after(rest, &fillers).unwrap_or(rest);
    let left_in = [
        "left in ",
        "left of ",
        "left this ",
        "left until ",
        "remaining in ",
        "remaining this ",
        "tilbage af ",
        "tilbage i ",
    ];
    if !name.is_empty()
        && let Some(period) = after(rest, &left_in)
    {
        let part = after(period, &["the ", "this "]).unwrap_or(period);
        if matches!(part, "today" | "day" | "dagen") {
            let midnight = Stamp {
                day: today + 1,
                minute: 0,
            };
            let name = if name == "time" { "" } else { name };
            return gap(name, now, midnight, "Now", "Until midnight".to_owned());
        }
        if let Some(end) = edge(&format!("end of {part}"), now) {
            let note = format!("Until {}", long_date(end.day));
            return gap(
                name,
                Stamp::on(today),
                Stamp::on(end.day + 1),
                "From today",
                note,
            );
        }
    }
    let until = ["until ", "till ", "til ", "to ", "before ", "indtil "];
    if let Some(target) = after(rest, &until)
        && (!name.is_empty() || !rest.starts_with("to "))
        && let Some(at) = when(target, now, 0)
    {
        let mut end = at;
        if at.minute >= 0 && at.day == today && at.minute <= now.minute {
            end.day += 1;
        }
        let note = if at.minute >= 0 {
            let day = end.day + at.minute / 1440;
            format!("{}{}", clock_text(at.minute), day_note(day, today))
        } else {
            long_date(end.day)
        };
        return gap(name, now, end, "From now", note);
    }
    if let Some(target) = after(rest, &["since ", "siden "])
        && let Some(at) = when(target, now, 0)
    {
        let mut start = at;
        if at.day > today && !target.contains("20") {
            start.day = if weekday_of(target).is_some() {
                at.day - 7
            } else {
                add_months(at.day, -12)
            };
        }
        let note = if at.minute >= 0 {
            clock_text(at.minute)
        } else {
            long_date(start.day)
        };
        return gap(name, start, now, "Until now", note);
    }
    let span = after(rest, &["between ", "from ", "mellem ", "fra "]).unwrap_or(rest);
    let (a, b) = split_any(span, &[" and ", " to ", " until ", " til ", " og "])?;
    let from = when(a, now, 0)?;
    let to = when(b, now, 0)?;
    let mut end = to;
    if from.minute >= 0 && to.minute >= 0 && to.day == from.day && to.minute <= from.minute {
        end.day += 1;
    }
    if from.minute < 0 && to.day < from.day {
        return Some(None);
    }
    let shown = |at: Stamp, day: i64| {
        if at.minute >= 0 {
            clock_text(at.minute)
        } else {
            long_date(day)
        }
    };
    gap(name, from, end, &shown(from, from.day), shown(to, end.day))
}

fn prime_answer(q: &str, left: &str) -> Option<Row> {
    let words: Vec<&str> = q.split_ascii_whitespace().collect();
    let [first, .., last] = words.as_slice() else {
        return None;
    };
    if !among(last, "prime primtal number") || !q.contains("prim") {
        return None;
    }
    let n = small_number(first)?;
    let mut factor = 2;
    while factor * factor <= n && !n.is_multiple_of(factor) {
        factor += 1;
    }
    let prime = n > 1 && factor * factor > n;
    let title = if prime { "Yes" } else { "No" };
    let card = Card {
        left: left.to_owned(),
        left_note: "Question".to_owned(),
        right: title.to_owned(),
        right_note: if prime {
            format!("{n} is a prime number")
        } else if n < 2 {
            "Primes start at 2".to_owned()
        } else {
            format!("{factor} × {}", n / factor)
        },
    };
    Some(answer_row(title, title, card, "calculator"))
}

/// The answer to `query`, or nothing when it reads like an ordinary search.
pub(crate) fn answer(query: &str, moment: &Moment, rates: &Rates) -> Option<Row> {
    let trimmed_query = query.trim_ascii();
    if trimmed_query.is_empty() || query.len() > MAX_QUERY {
        return None;
    }
    let q = plain(query);
    if q.is_empty() {
        return None;
    }
    let left = asked(query, &q);
    if moment.now != 0 {
        if let Some(row) = zone_answer(&q, moment) {
            return Some(row);
        }
        let now = moment.stamp(moment.offset);
        let full = trimmed_query.contains(' ');
        if let Some(row) = date_answer(&q, &left, now, full) {
            return Some(row);
        }
        let said = spoken(&q);
        if said != q
            && let Some(row) = date_answer(&said, &left, now, full)
        {
            return Some(row);
        }
    }
    prime_answer(&q, &left).or_else(|| math_answer(query, rates))
}

/// Fills `places` from lines of a name, a label and a time zone.
fn load_places(s: &mut State) {
    let path = Path::new(&s.assets).join("data/places.txt");
    let text = fs::read_to_string(path).unwrap_or_default();
    for line in text.split('\n') {
        if let [name, label, zone] = line.split('\t').collect::<Vec<_>>()[..] {
            s.places.insert(name.to_owned(), format!("{label}\t{zone}"));
        }
    }
}

/// The abbreviation of a time zone at `now`. An empty `name` is the local one.
fn short_zone(name: &str, now: i64) -> String {
    let mut storage = [0; 64];
    let count = native::zone_short(name.as_bytes(), now, &mut storage) as usize;
    storage
        .get(..count)
        .map(|bytes| String::from_utf8_lossy(bytes).into_owned())
        .unwrap_or_default()
}

/// Notes the time and the places the query mentions, before it is answered.
pub(crate) fn read_moment(s: &mut State) {
    let wall = chrono::Local::now();
    let now = wall.timestamp();
    s.moment = Moment {
        now,
        offset: i64::from(wall.offset().local_minus_utc()),
        ..Moment::default()
    };
    let q = plain(&s.query);
    let words: Vec<&str> = q.split_ascii_whitespace().collect();
    if !(2..=14).contains(&words.len()) {
        return;
    }
    if s.places.is_empty() {
        load_places(s);
    }
    s.moment.short = short_zone("", now);
    for from in 0..words.len() {
        for to in from + 1..=words.len().min(from + 4) {
            let name = words[from..to].join(" ");
            if name.len() < 2 || among(&name, "in at to is it as am and the of on time") {
                continue;
            }
            let Some((label, zone)) = s.places.get(&name).and_then(|place| place.split_once('\t'))
            else {
                continue;
            };
            let offset = native::zone(zone.as_bytes(), now);
            if offset != 0 {
                s.moment.zones.push(Zone {
                    label: label.to_owned(),
                    offset: i64::from(offset) - ZONE_BIAS,
                    short: short_zone(zone, now),
                    key: name,
                });
            }
        }
    }
}

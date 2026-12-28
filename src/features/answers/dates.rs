//! Calendar arithmetic and the dates, times and spans people write.

use crate::features::answers::{
    calculator::{counted, digits_value, letter},
    questions::{after, spoken},
};

const MONTHS: [&str; 12] = [
    "January",
    "February",
    "March",
    "April",
    "May",
    "June",
    "July",
    "August",
    "September",
    "October",
    "November",
    "December",
];

const WEEKDAYS: [&str; 7] = [
    "Monday",
    "Tuesday",
    "Wednesday",
    "Thursday",
    "Friday",
    "Saturday",
    "Sunday",
];

const MINUTES_PER_DAY: i64 = 1440;

/// A Gregorian date. Spans reach millions of years, far past what `chrono::NaiveDate` holds.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) struct Date {
    pub(crate) year: i32,
    pub(crate) month: u32,
    pub(crate) day: u32,
}

impl Date {
    /// The first three letters of the month.
    pub(crate) fn short_month(self) -> &'static str {
        &MONTHS[self.month as usize - 1][..3]
    }
}

/// A day counted from 1970-01-01 and a minute of that day, which is negative without a time.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) struct Stamp {
    pub(crate) day: i64,
    pub(crate) minute: i64,
}

impl Default for Stamp {
    fn default() -> Self {
        Self::on(0)
    }
}

impl Stamp {
    /// A day without a time.
    pub(crate) fn on(day: i64) -> Self {
        Self { day, minute: -1 }
    }
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub(crate) struct Span {
    pub(crate) months: i64,
    pub(crate) days: i64,
    pub(crate) workdays: i64,
    pub(crate) minutes: i64,
}

/// Whether `word` is one of the words in `list`, which are separated by single spaces.
pub(crate) fn among(word: &str, list: &str) -> bool {
    !word.is_empty() && list.split(' ').any(|item| item == word)
}

/// The date `day` days after 1970-01-01, counting in 400-year eras that start on 1 March.
pub(crate) fn day_date(day: i64) -> Date {
    let shifted = day + 719_468;
    let era = shifted.div_euclid(146_097);
    let of_era = shifted.rem_euclid(146_097);
    let year_of_era = (of_era - of_era / 1460 + of_era / 36_524 - of_era / 146_096) / 365;
    let of_year = of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    let from_march = (5 * of_year + 2) / 153;
    let month = if from_march < 10 {
        from_march + 3
    } else {
        from_march - 9
    };
    Date {
        year: (year_of_era + era * 400 + i64::from(month <= 2)) as i32,
        month: month as u32,
        day: (of_year - (153 * from_march + 2) / 5 + 1) as u32,
    }
}

/// Days from 1970-01-01 to `date`, the inverse of [`day_date`].
pub(crate) fn date_day(date: Date) -> i64 {
    let month = i64::from(date.month);
    let year = i64::from(date.year) - i64::from(month <= 2);
    let era = year.div_euclid(400);
    let year_of_era = year.rem_euclid(400);
    let from_march = if month > 2 { month - 3 } else { month + 9 };
    let of_year = (153 * from_march + 2) / 5 + i64::from(date.day) - 1;
    let of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + of_year;
    era * 146_097 + of_era - 719_468
}

fn days_in_month(year: i32, month: u32) -> u32 {
    match month {
        2 if year % 4 == 0 && (year % 100 != 0 || year % 400 == 0) => 29,
        2 => 28,
        4 | 6 | 9 | 11 => 30,
        _ => 31,
    }
}

/// The day `months` months after `day`, on the last of the month when that is shorter.
pub(crate) fn add_months(day: i64, months: i64) -> i64 {
    let date = day_date(day);
    let total = i64::from(date.year) * 12 + i64::from(date.month) - 1 + months;
    let year = total.div_euclid(12) as i32;
    let month = total.rem_euclid(12) as u32 + 1;
    date_day(Date {
        year,
        month,
        day: date.day.min(days_in_month(year, month)),
    })
}

/// Reads a date written exactly as `YYYY-MM-DD`.
pub(crate) fn parse_date(text: &str) -> Option<Date> {
    let shaped = text.len() == 10
        && text.bytes().enumerate().all(|(i, b)| match i {
            4 | 7 => b == b'-',
            _ => b.is_ascii_digit(),
        });
    if !shaped {
        return None;
    }
    let year = text[..4].parse().ok()?;
    let month = text[5..7].parse().ok()?;
    let day = text[8..].parse().ok()?;
    let real = (1..=12).contains(&month) && (1..=days_in_month(year, month)).contains(&day);
    real.then_some(Date { year, month, day })
}

/// Days since Monday.
pub(crate) fn weekday_index(day: i64) -> i64 {
    (day + 3).rem_euclid(7)
}

pub(crate) fn weekday_name(day: i64) -> &'static str {
    WEEKDAYS[weekday_index(day) as usize]
}

pub(crate) fn short_date(day: i64) -> String {
    let Date { year, month, day } = day_date(day);
    format!("{day} {} {year}", MONTHS[month as usize - 1])
}

pub(crate) fn long_date(day: i64) -> String {
    format!("{} {}", weekday_name(day), short_date(day))
}

pub(crate) fn clock_text(minute: i64) -> String {
    let at = minute.rem_euclid(MINUTES_PER_DAY);
    format!("{:02}:{:02}", at / 60, at % 60)
}

/// The ISO 8601 week, which belongs to the year that holds its Thursday.
pub(crate) fn week_number(day: i64) -> i64 {
    let thursday = day + 3 - weekday_index(day);
    (thursday - year_start(day_date(thursday).year)) / 7 + 1
}

fn year_start(year: i32) -> i64 {
    date_day(Date {
        year,
        month: 1,
        day: 1,
    })
}

pub(crate) fn week_start(week: i64, year: i32) -> i64 {
    let fourth = year_start(year) + 3;
    fourth - weekday_index(fourth) + (week - 1) * 7
}

/// The day of a real date in a four-digit year.
fn calendar_day(year: i32, month: u64, day: u64) -> Option<i64> {
    parse_date(&format!("{year}-{month:02}-{day:02}")).map(date_day)
}

/// The next time a date comes around, counting today.
fn upcoming(today: i64, month: u64, day: u64) -> Option<i64> {
    let year = day_date(today).year;
    calendar_day(year, month, day)
        .filter(|&found| found >= today)
        .or_else(|| calendar_day(year + 1, month, day))
}

/// Easter Sunday by the anonymous Gregorian algorithm.
fn easter(year: i32) -> i64 {
    let y = i64::from(year);
    let a = y % 19;
    let b = y / 100;
    let c = y % 100;
    let h = (19 * a + b - b / 4 - (b - (b + 8) / 25 + 1) / 3 + 15) % 30;
    let l = (32 + 2 * (b % 4) + 2 * (c / 4) - h - c % 4) % 7;
    let n = h + l - 7 * ((a + 11 * h + 22 * l) / 451) + 114;
    calendar_day(year, (n / 31) as u64, (n % 31 + 1) as u64).unwrap_or(0)
}

/// Days since Monday for the name of a weekday.
pub(crate) fn weekday_of(word: &str) -> Option<i64> {
    Some(match word {
        "monday" | "mon" | "mandag" => 0,
        "tuesday" | "tue" | "tues" | "tirsdag" => 1,
        "wednesday" | "wed" | "onsdag" => 2,
        "thursday" | "thu" | "thurs" | "torsdag" => 3,
        "friday" | "fri" | "fredag" => 4,
        "saturday" | "sat" | "lørdag" => 5,
        "sunday" | "sun" | "søndag" => 6,
        _ => return None,
    })
}

/// The number, from 1 to 12, for the name of a month.
fn month_of(word: &str) -> Option<u64> {
    Some(match word {
        "january" | "jan" | "januar" => 1,
        "february" | "feb" | "februar" => 2,
        "march" | "mar" | "marts" => 3,
        "april" | "apr" => 4,
        "may" | "maj" => 5,
        "june" | "jun" | "juni" => 6,
        "july" | "jul" | "juli" => 7,
        "august" | "aug" => 8,
        "september" | "sep" | "sept" => 9,
        "october" | "oct" | "oktober" | "okt" => 10,
        "november" | "nov" => 11,
        "december" | "dec" => 12,
        _ => return None,
    })
}

pub(crate) fn small_number(text: &str) -> Option<u64> {
    if text.len() > 9 {
        return None;
    }
    text.parse().ok()
}

fn holiday(text: &str, today: i64) -> Option<i64> {
    let (month, day) = match text {
        "christmas" | "christmas day" | "xmas" => (12, 25),
        "christmas eve" | "juleaften" | "jul" => (12, 24),
        "new year" | "new years" | "new year's" | "new year's day" | "new years day" | "nytår" => {
            (1, 1)
        }
        "new year's eve" | "new years eve" | "nytårsaften" => (12, 31),
        "halloween" => (10, 31),
        "valentine's day" | "valentines day" | "valentine's" | "valentines" => (2, 14),
        "sankt hans" => (6, 23),
        "easter" | "easter sunday" | "påske" => {
            let year = day_date(today).year;
            let found = easter(year);
            return Some(if found >= today {
                found
            } else {
                easter(year + 1)
            });
        }
        _ => return None,
    };
    upcoming(today, month, day)
}

fn written_date(text: &str, today: i64) -> Option<i64> {
    if let Some(date) = parse_date(text) {
        return Some(date_day(date));
    }
    for mark in ['/', '.'] {
        let parts: Vec<&str> = text.split(mark).collect();
        if !(2..=3).contains(&parts.len()) || text.contains(' ') {
            continue;
        }
        let (Some(day), Some(month)) = (small_number(parts[0]), small_number(parts[1])) else {
            continue;
        };
        match parts.get(2) {
            // "3.5" is a number, so a date with a point needs a second one.
            None if mark == '.' => {}
            None | Some(&"") => return upcoming(today, month, day),
            Some(year) => {
                if let Some(year) = small_number(year) {
                    let year = if year < 100 { year + 2000 } else { year };
                    return calendar_day(year as i32, month, day);
                }
            }
        }
    }
    let mut day = 0;
    let mut month = None;
    let mut year = 0;
    for raw in text.replace(',', " ").split_ascii_whitespace() {
        let part = raw.trim_matches('.');
        if part == "of" || part == "den" {
            continue;
        }
        let digits = part.bytes().take_while(u8::is_ascii_digit).count();
        if digits == 0 {
            if month.is_some() {
                return None;
            }
            month = Some(month_of(part)?);
            continue;
        }
        let (number, ending) = part.split_at(digits);
        if !ending.is_empty() && !among(ending, "st nd rd th") {
            return None;
        }
        let value = small_number(number)?;
        if digits == 4 && year == 0 {
            year = value;
        } else if digits <= 2 && day == 0 {
            day = value;
        } else {
            return None;
        }
    }
    let month = month?;
    if year != 0 {
        return calendar_day(year as i32, month, day.max(1));
    }
    if day == 0 {
        return None;
    }
    upcoming(today, month, day)
}

/// The minute of the day in `raw`. A lone hour counts only when `loose` or when it says so itself.
fn clock_time(raw: &str, loose: bool) -> Option<i64> {
    let mut text = raw.trim_ascii();
    let mut sure = loose;
    if let Some(rest) = after(text, &["at ", "kl. ", "kl ", "klokken "]) {
        text = rest;
        sure = true;
    }
    match text {
        "noon" | "midday" | "middag" => return Some(720),
        "midnight" | "midnat" => return Some(MINUTES_PER_DAY),
        _ => {}
    }
    let mut half = None;
    for (tail, shift) in [
        ("am", Some(0)),
        ("a.m.", Some(0)),
        ("pm", Some(720)),
        ("p.m.", Some(720)),
        ("o'clock", None),
    ] {
        if let Some(rest) = text.strip_suffix(tail).filter(|rest| !rest.is_empty()) {
            text = rest.trim_ascii();
            sure = true;
            half = shift;
            break;
        }
    }
    let dotted = text.replace('.', ":");
    let (hour, minute) = match dotted.split_once(':') {
        Some((hour, minute)) => {
            if minute.len() != 2 || (text.contains('.') && !sure) {
                return None;
            }
            (small_number(hour)?, small_number(minute)?)
        }
        None if sure => (small_number(&dotted)?, 0),
        None => return None,
    };
    if minute > 59 || hour > 24 || (half.is_some() && !(1..=12).contains(&hour)) {
        return None;
    }
    let hour = if half.is_some() { hour % 12 } else { hour };
    Some((hour * 60 + minute) as i64 + half.unwrap_or(0))
}

/// Reads a span such as "two weeks" or "1h30".
pub(crate) fn span_of(raw: &str) -> Option<Span> {
    let text = spoken(raw);
    let mut spaced = String::with_capacity(text.len());
    let mut last = 0;
    for (i, pair) in text.as_bytes().windows(2).enumerate() {
        if pair[0].is_ascii_digit() && letter(pair[1]) {
            spaced.push_str(&text[last..=i]);
            spaced.push(' ');
            last = i + 1;
        }
    }
    spaced.push_str(&text[last..]);
    span_words(&spaced)
}

fn span_words(text: &str) -> Option<Span> {
    let mut out = Span::default();
    let mut amount = 1.0;
    let mut waiting = false;
    let mut any = false;
    for word in text.split_ascii_whitespace() {
        if matches!(word, "and" | "og" | "business" | "working") {
            continue;
        }
        if word.starts_with(|c: char| c.is_ascii_digit()) {
            if waiting {
                return None;
            }
            amount = digits_value(word).filter(|&value| value <= 1_000_000.0)?;
            waiting = true;
            continue;
        }
        let minutes = match word {
            "minute" | "minutes" | "min" | "mins" | "minut" | "minutter" => 1.0,
            "h" | "hr" | "hrs" | "hour" | "hours" | "time" | "timer" => 60.0,
            _ => 0.0,
        };
        let days = match word {
            "day" | "days" | "d" | "dag" | "dage" => 1.0,
            "week" | "weeks" | "wk" | "uge" | "uger" => 7.0,
            "fortnight" | "fortnights" => 14.0,
            _ => 0.0,
        };
        if minutes > 0.0 {
            out.minutes += (amount * minutes).round() as i64;
        } else if days > 0.0 {
            let total: f64 = amount * days;
            out.days += total.floor() as i64;
            out.minutes += (total.fract() * MINUTES_PER_DAY as f64).round() as i64;
        } else {
            if amount.fract() != 0.0 {
                return None;
            }
            let n = amount as i64;
            match word {
                "month" | "months" | "måned" | "måneder" => out.months += n,
                "quarter" | "quarters" | "kvartal" => out.months += n * 3,
                "year" | "years" | "år" => out.months += n * 12,
                "decade" | "decades" => out.months += n * 120,
                "workday" | "workdays" | "weekdays" | "hverdage" => out.workdays += n,
                _ => return None,
            }
        }
        amount = 1.0;
        waiting = false;
        any = true;
    }
    (any && !waiting).then_some(out)
}

/// `at` moved by `by`, forwards when `sign` is 1 and backwards when it is -1.
fn moved(at: Stamp, by: Span, sign: i64, now: Stamp) -> Stamp {
    let mut day = at.day;
    if by.months != 0 {
        day = add_months(day, by.months * sign);
    }
    day += by.days * sign;
    let mut left = by.workdays;
    while left > 0 {
        day += sign;
        if weekday_index(day) < 5 {
            left -= 1;
        }
    }
    if by.minutes == 0 {
        return Stamp {
            day,
            minute: at.minute,
        };
    }
    let from = if at.minute < 0 { now.minute } else { at.minute };
    let total = from + by.minutes * sign;
    Stamp {
        day: day + total.div_euclid(MINUTES_PER_DAY),
        minute: total.rem_euclid(MINUTES_PER_DAY),
    }
}

/// The first or last day of a period, as in "end of next month".
pub(crate) fn edge(text: &str, now: Stamp) -> Option<Stamp> {
    let start = after(text, &["start of ", "beginning of ", "first day of "]);
    let raw = start.or_else(|| after(text, &["end of ", "last day of ", "slutningen af "]))?;
    let mut period = after(raw, &["the ", "this "]).unwrap_or(raw);
    let mut ahead = 0;
    if let Some(rest) = after(period, &["next "]) {
        ahead = 1;
        period = rest;
    }
    if let Some(rest) = after(period, &["last "]) {
        ahead = -1;
        period = rest;
    }
    let (from, to) = if period == "week" || period == "ugen" {
        let from = now.day - weekday_index(now.day) + ahead * 7;
        (from, from + 6)
    } else {
        let date = day_date(now.day);
        let this_month = u64::from(date.month);
        let (first, size) = match period {
            "year" | "året" => (year_start(date.year), 12),
            "quarter" => {
                let month = (this_month - 1) / 3 * 3 + 1;
                (calendar_day(date.year, month, 1).unwrap_or(now.day), 3)
            }
            "month" | "måneden" => (calendar_day(date.year, this_month, 1).unwrap_or(now.day), 1),
            _ => {
                let month = month_of(period)?;
                let year = date.year + i32::from(month < this_month);
                (calendar_day(year, month, 1).unwrap_or(now.day), 1)
            }
        };
        let from = add_months(first, ahead * size);
        (from, add_months(from, size) - 1)
    };
    Some(Stamp::on(if start.is_some() { from } else { to }))
}

/// Reads a day, a time or both, relative to `now`. `depth` counts the nested readings so far.
pub(crate) fn when(raw: &str, now: Stamp, depth: u64) -> Option<Stamp> {
    if depth > 4 {
        return None;
    }
    let raw = raw.trim_ascii();
    let text = after(raw, &["on ", "the ", "d. ", "den ", "på "]).unwrap_or(raw);
    if text.is_empty() {
        return None;
    }
    let today = Stamp::on(now.day);
    let months = |months, sign| {
        let by = Span {
            months,
            ..Span::default()
        };
        Some(moved(now, by, sign, now))
    };
    match text {
        "now" | "right now" | "nu" => return Some(now),
        "today" | "i dag" | "idag" | "tonight" => return Some(today),
        "tomorrow" | "i morgen" | "imorgen" => return Some(Stamp::on(now.day + 1)),
        "yesterday" | "i går" | "igår" => return Some(Stamp::on(now.day - 1)),
        "day after tomorrow" | "overmorgen" | "i overmorgen" => {
            return Some(Stamp::on(now.day + 2));
        }
        "day before yesterday" | "i forgårs" | "forgårs" => return Some(Stamp::on(now.day - 2)),
        "next week" | "næste uge" => return Some(Stamp::on(now.day + 7)),
        "last week" | "sidste uge" => return Some(Stamp::on(now.day - 7)),
        "next month" | "næste måned" => return months(1, 1),
        "last month" => return months(1, -1),
        "next year" | "næste år" => return months(12, 1),
        "last year" => return months(12, -1),
        _ => {}
    }
    if let Some(day) = holiday(text, now.day) {
        return Some(Stamp::on(day));
    }
    if let Some(at) = edge(text, now) {
        return Some(at);
    }
    if let Some(day) = written_date(text, now.day) {
        return Some(Stamp::on(day));
    }
    if let Some(minute) = clock_time(text, false) {
        return Some(Stamp {
            day: now.day,
            minute,
        });
    }
    if let Some(day) = named_weekday(text, now.day) {
        return Some(Stamp::on(day));
    }
    if let Some(by) = after(text, &["in ", "om "]).and_then(span_of) {
        return Some(moved(today, by, 1, now));
    }
    if let Some(by) = after(text, &["for "])
        .and_then(|rest| rest.strip_suffix(" siden"))
        .and_then(span_of)
    {
        return Some(moved(today, by, -1, now));
    }
    for (tail, sign) in [
        (" ago", -1),
        (" from now", 1),
        (" from today", 1),
        (" later", 1),
    ] {
        if let Some(rest) = text.strip_suffix(tail) {
            return Some(moved(today, span_of(rest)?, sign, now));
        }
    }
    for (word, sign) in [
        (" after ", 1),
        (" from ", 1),
        (" efter ", 1),
        (" before ", -1),
        (" før ", -1),
    ] {
        if let Some((span, anchor)) = text.split_once(word)
            && let Some(by) = span_of(span)
            && let Some(at) = when(anchor, now, depth + 1)
        {
            return Some(moved(at, by, sign, now));
        }
    }
    for (word, sign) in [(" + ", 1), (" - ", -1), (" plus ", 1), (" minus ", -1)] {
        if let Some((anchor, span)) = text.rsplit_once(word)
            && let Some(at) = when(anchor, now, depth + 1)
            && let Some(by) = span_of(span).or_else(|| bare_span(span, at))
        {
            return Some(moved(at, by, sign, now));
        }
    }
    if let Some((weekday, span)) = text.split_once(" in ")
        && let Some(target) = weekday_of(weekday)
        && let Some(by) = span_of(span)
    {
        let day = moved(today, by, 1, now).day;
        return Some(Stamp::on(day - weekday_index(day) + target));
    }
    for word in [" at ", " kl. ", " kl ", " "] {
        if let Some((day, time)) = text.rsplit_once(word)
            && let Some(minute) = clock_time(time, word != " ")
            && let Some(at) = timed(day, minute, now, depth)
        {
            return Some(at);
        }
        if let Some((time, day)) = text.split_once(' ')
            && let Some(minute) = clock_time(time, false)
            && let Some(at) = timed(day, minute, now, depth)
        {
            return Some(at);
        }
    }
    None
}

/// The day a weekday name means, which is never today itself.
fn named_weekday(text: &str, now: i64) -> Option<i64> {
    let today = weekday_index(now);
    let coming = |target: i64| now + (target - today + 6) % 7 + 1;
    let named = |prefixes: &[&str]| after(text, prefixes).and_then(weekday_of);
    if let Some(target) = weekday_of(text).or_else(|| named(&["this ", "coming ", "på "])) {
        return Some(coming(target));
    }
    if let Some(target) = named(&["next ", "næste "]) {
        return Some(now - today + 7 + target);
    }
    named(&["last ", "sidste "]).map(|target| now - (today - target + 6) % 7 - 1)
}

/// Reads a number without a unit as days after a day and as hours after a time.
fn bare_span(text: &str, at: Stamp) -> Option<Span> {
    let n = small_number(text)? as i64;
    Some(if at.minute < 0 {
        Span {
            days: n,
            ..Span::default()
        }
    } else {
        Span {
            minutes: n * 60,
            ..Span::default()
        }
    })
}

/// The day in `text` at `minute`, unless `text` already holds a time.
fn timed(text: &str, minute: i64, now: Stamp, depth: u64) -> Option<Stamp> {
    let at = when(text, now, depth + 1)?;
    (at.minute < 0).then_some(Stamp {
        day: at.day,
        minute,
    })
}

pub(crate) fn relative_day(day: i64, today: i64) -> String {
    match day - today {
        0 => "Today".to_owned(),
        1 => "Tomorrow".to_owned(),
        -1 => "Yesterday".to_owned(),
        gap if gap > 0 => format!("In {gap} days"),
        gap => format!("{} days ago", -gap),
    }
}

/// Mondays to Fridays from `from` up to but not including `to`, counting no more than 100,000.
pub(crate) fn workdays_between(from: i64, to: i64) -> i64 {
    (from..to)
        .filter(|&day| weekday_index(day) < 5)
        .take(100_000)
        .count() as i64
}

/// The time between two days in whole years, months and days.
pub(crate) fn long_gap(from: i64, to: i64) -> String {
    let mut months = 0;
    while months < 12_000 && add_months(from, months + 1) <= to {
        months += 1;
    }
    let days = to - add_months(from, months);
    let mut parts = Vec::new();
    if months >= 12 {
        parts.push(counted((months / 12) as u64, "year"));
    }
    if months % 12 > 0 {
        parts.push(counted((months % 12) as u64, "month"));
    }
    if days > 0 || parts.is_empty() {
        parts.push(counted(days as u64, "day"));
    }
    parts.join(" ")
}

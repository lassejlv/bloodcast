//! Unit and currency conversions, with ECB reference rates kept on disk for offline use.

use std::{fs::File, io::Read, path::Path};

use serde::{Deserialize, Serialize};

use crate::{
    app::{
        jobs::{Job, write_atomic},
        navigation::refresh,
        state::{Page, State},
        toasts::{Tone, toast},
    },
    features::answers::{
        calculator::{fixed, solve, trimmed},
        dates::parse_date,
        questions::after,
        units::{MONEY, symbol},
    },
    search::{
        catalog::{Kind, Row},
        ranking::lower,
    },
};

const RATES_FILE: &str = "rates.json";
const MAX_RATES_BYTES: u64 = 8192;
const MAX_FEED_BYTES: usize = 65536;
const RATES_DATE: &str = "2026-12-24";

/// ECB reference rates for [`RATES_DATE`], used until a newer release is saved.
const RATES: [(&str, f64); 29] = [
    ("USD", 1.0695),
    ("JPY", 173.21),
    ("CZK", 24.493),
    ("DKK", 7.4748),
    ("GBP", 0.83718),
    ("HUF", 365.58),
    ("PLN", 4.4243),
    ("RON", 5.3489),
    ("SEK", 11.2380),
    ("CHF", 0.9249),
    ("ISK", 135.80),
    ("NOK", 10.6640),
    ("TRY", 55.1905),
    ("AUD", 1.6412),
    ("BRL", 6.0418),
    ("CAD", 1.5362),
    ("CNY", 7.1433),
    ("HKD", 8.3825),
    ("IDR", 19709.66),
    ("ILS", 3.5323),
    ("INR", 99.3505),
    ("KRW", 1427.52),
    ("MXN", 21.3220),
    ("MYR", 4.4481),
    ("NZD", 1.9855),
    ("PHP", 68.560),
    ("SGD", 1.3894),
    ("THB", 36.267),
    ("ZAR", 18.9841),
];

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub(crate) struct Quote {
    pub(crate) code: String,
    pub(crate) per_euro: f64,
}

/// Rates as they are stored and read, before [`checked_rates`] accepts them.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub(crate) struct RateSheet {
    pub(crate) date: String,
    pub(crate) quotes: Vec<Quote>,
}

#[derive(Debug, Clone, PartialEq)]
pub(crate) struct Rates {
    pub(crate) date: String,
    pub(crate) quotes: Vec<Quote>,
}

impl Default for Rates {
    fn default() -> Self {
        Self {
            date: RATES_DATE.to_owned(),
            quotes: RATES
                .iter()
                .map(|&(code, per_euro)| Quote {
                    code: code.to_owned(),
                    per_euro,
                })
                .collect(),
        }
    }
}

/// Accepts a sheet only when it is complete, dated and no older than the built-in rates.
fn checked_rates(sheet: RateSheet) -> Option<Rates> {
    parse_date(&sheet.date)?;
    if sheet.date.as_str() < RATES_DATE {
        return None;
    }
    let mut codes: Vec<&str> = Vec::with_capacity(sheet.quotes.len());
    for Quote { code, per_euro } in &sheet.quotes {
        let named = code.len() == 3 && code.bytes().all(|b| b.is_ascii_uppercase());
        if !named || code == "EUR" || codes.contains(&code.as_str()) {
            return None;
        }
        if !per_euro.is_finite() || *per_euro <= 0.0 {
            return None;
        }
        codes.push(code);
    }
    if !["USD", "DKK", "GBP"]
        .iter()
        .all(|code| codes.contains(code))
    {
        return None;
    }
    let RateSheet { date, quotes } = sheet;
    Some(Rates { date, quotes })
}

/// The saved rates in the `data` directory, or the built-in ones when they are missing or invalid.
pub(crate) fn load_rates(data: &str) -> Rates {
    read_saved(&Path::new(data).join(RATES_FILE))
        .and_then(|bytes| serde_json::from_slice(&bytes).ok())
        .and_then(checked_rates)
        .unwrap_or_default()
}

/// Reads a small regular file, refusing links and anything larger than [`MAX_RATES_BYTES`].
fn read_saved(path: &Path) -> Option<Vec<u8>> {
    if !path.symlink_metadata().ok()?.is_file() {
        return None;
    }
    let mut bytes = Vec::new();
    let read = File::open(path)
        .ok()?
        .take(MAX_RATES_BYTES + 1)
        .read_to_end(&mut bytes)
        .ok()?;
    (read as u64 <= MAX_RATES_BYTES).then_some(bytes)
}

/// The value of the attribute `name` in `text`, or nothing when it is absent.
fn quoted(text: &str, name: &str) -> String {
    let plain = text.replace('"', "'");
    plain
        .split_once(&format!("{name}='"))
        .and_then(|(_, rest)| rest.split_once('\''))
        .map(|(value, _)| value.to_owned())
        .unwrap_or_default()
}

/// Reads the ECB daily feed, which must hold exactly one release.
pub(crate) fn read_feed(xml: &str) -> Option<Rates> {
    if xml.len() > MAX_FEED_BYTES || xml.matches(" time=").count() != 1 {
        return None;
    }
    let mut sheet = RateSheet {
        date: String::new(),
        quotes: Vec::new(),
    };
    for cube in xml.split("<Cube ") {
        let day = quoted(cube, "time");
        if !day.is_empty() {
            sheet.date = day;
            continue;
        }
        let code = quoted(cube, "currency");
        if code.is_empty() {
            continue;
        }
        let per_euro = quoted(cube, "rate").parse().unwrap_or(0.0);
        sheet.quotes.push(Quote { code, per_euro });
    }
    checked_rates(sheet)
}

pub(crate) fn rates_job() -> Job {
    let curl = if cfg!(target_os = "macos") {
        "/usr/bin/curl"
    } else {
        "curl"
    };
    let argv = [
        curl,
        "-fsS",
        "--proto",
        "=https",
        "--max-time",
        "10",
        "--max-filesize",
        "65536",
        "https://www.ecb.europa.eu/stats/eurofxref/eurofxref-daily.xml",
    ];
    Job {
        kind: "rates".to_owned(),
        argv: argv.map(str::to_owned).to_vec(),
        seconds: 15,
        ..Job::default()
    }
}

/// Saves and applies a downloaded feed, keeping the previous rates unless every step succeeds.
pub(crate) fn finish_rates(s: &mut State, xml: &str) {
    s.rates_busy = false;
    s.changed = true;
    toast(s, Tone::Failure, "Update failed. Previous rates retained.");
    let Some(rates) = read_feed(xml) else { return };
    if save_rates(&s.data, &rates).is_err() {
        return;
    }
    toast(
        s,
        Tone::Success,
        &format!("ECB reference rates · {}", rates.date),
    );
    s.rates = rates;
    if matches!(s.page, Page::Home | Page::Calculator) {
        refresh(s);
    }
}

fn save_rates(data: &str, rates: &Rates) -> std::io::Result<()> {
    let sheet = RateSheet {
        date: rates.date.clone(),
        quotes: rates.quotes.clone(),
    };
    let path = Path::new(data).join(RATES_FILE);
    write_atomic(&path.to_string_lossy(), &serde_json::to_vec(&sheet)?)
}

/// `query` in lower case with one word for "to" and single spaces.
pub(crate) fn conversion_text(query: &str) -> String {
    let arrows = lower(query)
        .replace("->", " to ")
        .replace(['→', '='], " to ");
    let words: Vec<&str> = arrows.split_ascii_whitespace().collect();
    let q = words
        .join(" ")
        .replace(" into ", " to ")
        .replace(" til ", " to ");
    match after(&q, &["convert "]) {
        Some(rest) => rest.to_owned(),
        None => q,
    }
}

/// The conversion `query` asks for, or nothing when it asks for something else.
#[cfg_attr(
    not(test),
    expect(dead_code, reason = "the app reaches conversions through `answer`")
)]
pub(crate) fn convert(query: &str, rates: &Rates) -> Option<Row> {
    let found = solve(&conversion_text(query), rates)?;
    if !found.converted || found.source.is_none() {
        return None;
    }
    let money = found.result.dims == MONEY;
    let value = found.result.value;
    let answer = if !found.text.is_empty() {
        found.text.clone()
    } else if money && (value == 0.0 || value.abs() >= 0.01) {
        fixed(value, 2)
    } else {
        trimmed(value, 8)
    };
    let title = if found.text.is_empty() {
        format!("{answer} {}", symbol(&found.result))
    } else {
        answer.clone()
    };
    Some(Row {
        title,
        id: answer,
        subtitle: if money {
            format!("ECB · {}", rates.date)
        } else {
            query.trim_ascii().to_owned()
        },
        kind: Kind::Copy,
        icon: "calculator".to_owned(),
        ..Row::default()
    })
}

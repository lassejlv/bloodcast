use std::{fs, path::PathBuf, process};

use crate::{
    app::{jobs::write_atomic, state::State},
    features::answers::conversions::{Rates, convert, finish_rates, load_rates, read_feed},
    search::catalog::Kind,
};

/// A directory for one test, removed when the test ends.
struct DataDir(PathBuf);

impl DataDir {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!("bloodcast-{name}-{}", process::id()));
        fs::create_dir_all(&path).expect("the temporary directory is writable");
        Self(path)
    }

    fn path(&self) -> &str {
        self.0.to_str().expect("the temporary path is UTF-8")
    }

    fn save_rates(&self, json: &str) {
        let path = self.0.join("rates.json");
        let path = path.to_str().expect("the temporary path is UTF-8");
        write_atomic(path, json.as_bytes()).expect("the temporary directory is writable");
    }
}

impl Drop for DataDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn title(query: &str, rates: &Rates) -> Option<String> {
    convert(query, rates).map(|row| row.title)
}

fn assert_titles(cases: &[(&str, &str)]) {
    let rates = Rates::default();
    for (query, expected) in cases {
        assert_eq!(
            title(query, &rates).as_deref(),
            Some(*expected),
            "query {query:?}"
        );
    }
}

#[test]
fn unit_answers_include_the_destination_and_copy_just_the_number() {
    let row = convert("1 mile in km", &Rates::default()).expect("a conversion");
    assert_eq!(row.title, "1.609344 km");
    assert_eq!(row.id, "1.609344");
    assert_eq!(row.kind, Kind::Copy);
    assert_eq!(row.icon, "calculator");
    assert_eq!(row.subtitle, "1 mile in km");
    assert_titles(&[
        ("convert  2,5km   to metres", "2500 m"),
        ("12in in cm", "30.48 cm"),
        ("2 * 3 feet → inches", "72 in"),
        ("100 km/h to mph", "62.13711922 mph"),
        ("250 mL = L", "0.25 L"),
    ]);
}

#[test]
fn temperature_uses_offsets_including_absolute_zero() {
    assert_titles(&[
        ("32°F to °C", "0 °C"),
        ("-40 celsius in fahrenheit", "-40 °F"),
        ("0 K to C", "-273.15 °C"),
        ("-459.67 F to kelvin", "0 K"),
    ]);
}

#[test]
fn duration_mass_and_decimal_and_binary_storage_units() {
    assert_titles(&[
        ("1.5 hours into minutes", "90 min"),
        ("72h to days", "3 d"),
        ("1 sec to ms", "1000 ms"),
        ("2 pounds to kg", "0.90718474 kg"),
        ("1 lb to ounces", "16 oz"),
        ("1GB to mb", "1000 MB"),
        ("2 GiB -> MiB", "2048 MiB"),
        ("32 bits in bytes", "4 B"),
    ]);
}

#[test]
fn ecb_cross_rates_work_offline_and_show_the_actual_reference_date() {
    let row = convert("$100 in Danish kroner", &Rates::default()).expect("a conversion");
    assert_eq!(row.title, "698.91 DKK");
    assert_eq!(row.id, "698.91");
    assert_eq!(row.subtitle, "ECB · 2026-12-24");
    assert_titles(&[
        ("100kr til dollars", "14.31 USD"),
        ("€20 to pounds", "16.74 GBP"),
        ("GBP 100 to USD", "127.75 USD"),
        ("50 DKK to £", "5.60 GBP"),
        ("EUR to JPY", "173.21 JPY"),
    ]);
}

#[test]
fn incomplete_and_unrelated_queries_are_not_conversions() {
    let rates = Rates::default();
    for query in [
        "",
        "1 kg",
        "2 kg in",
        "1 / 0 m to ft",
        "20 min to meters",
        "3..2m to ft",
        "banana to kg",
        "400 dkk to grams",
        "2 kg to kg",
        "3 5 km to m",
        "€10 USD to GBP",
        "open in browser",
        "1.5 🐕 to feet",
    ] {
        assert_eq!(title(query, &rates), None, "query {query:?}");
    }
}

#[test]
fn ecb_cache_accepts_only_complete_dated_rates() {
    let data = DataDir::new("rates-cache");
    assert_eq!(load_rates(data.path()).date, "2026-12-24");
    let valid = r#"{"date":"2026-12-28","quotes":[{"code":"DKK","per_euro":7.5},{"code":"GBP","per_euro":0.8},{"code":"USD","per_euro":1.1}]}"#;
    data.save_rates(valid);
    let rates = load_rates(data.path());
    assert_eq!(rates.date, "2026-12-28");
    assert_eq!(rates.quotes[0].per_euro, 7.5);
    let row = convert("10 euros in dkk", &rates).expect("a conversion");
    assert_eq!(row.title, "75.00 DKK");
    assert_eq!(row.subtitle, "ECB · 2026-12-28");
    for bad in [
        "invalid".to_owned(),
        "{}".to_owned(),
        valid.replace("2026-12-28", "2026-12-32"),
        valid.replace("2026-12-28", "2025-01-01"),
        valid.replace("7.5", "0"),
        valid.replace("GBP", "USD"),
        valid.replace("USD", "SEK"),
    ] {
        data.save_rates(&bad);
        let rates = load_rates(data.path());
        assert_eq!(rates.date, Rates::default().date, "saved rates {bad}");
    }
}

#[test]
fn reads_one_complete_ecb_daily_release_and_keeps_the_saved_rates_when_a_refresh_fails() {
    let daily = r#"
<Cube><Cube time='2026-12-28'>
  <Cube currency='DKK' rate='7.4748'/>
  <Cube currency="USD" rate="1.0695"/>
  <Cube currency='GBP' rate='0.83718'/>
</Cube></Cube>
"#;
    let rates = read_feed(daily).expect("a complete release");
    assert_eq!(rates.date, "2026-12-28");
    assert_eq!(rates.quotes.len(), 3);
    assert_eq!(rates.quotes[1].code, "USD");
    assert_eq!(rates.quotes[1].per_euro, 1.0695);
    let broken = [
        format!("{daily}{daily}"),
        daily.replace("12-28", "02-30"),
        daily.replace("USD", "CAD"),
        daily.replace("DKK", "USD"),
        daily.replace("7.4748", "0"),
        daily.replace("1.0695", "NaN"),
        "<html>".to_owned(),
        String::new(),
        "x".repeat(65537),
    ];
    for xml in &broken {
        assert_eq!(read_feed(xml), None, "feed {xml:.80}");
    }
    let data = DataDir::new("rates-refresh");
    let mut s = State {
        home: data.path().to_owned(),
        assets: data.path().to_owned(),
        data: data.path().to_owned(),
        rates_busy: true,
        ..State::default()
    };
    finish_rates(&mut s, daily);
    assert!(!s.rates_busy);
    assert_eq!(s.rates.date, "2026-12-28");
    assert_eq!(load_rates(data.path()).date, "2026-12-28");
    for xml in &broken {
        finish_rates(&mut s, xml);
    }
    assert_eq!(load_rates(data.path()).date, "2026-12-28");
    assert!(s.notice.starts_with("Update failed"));
}

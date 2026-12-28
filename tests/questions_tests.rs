use crate::{
    app::{actions::action_title, navigation::refresh, state::State},
    features::{
        answers::{
            conversions::Rates,
            questions::{Moment, Zone, answer},
        },
        desktop::system::{system_argv, system_rows, system_warning},
        intents::{finish_reader, unread},
    },
    search::{
        catalog::{Kind, Row, Settings, builtins},
        ranking::rank,
    },
};

fn saturday() -> Moment {
    Moment {
        now: 1_798_307_700,
        offset: 3600,
        ..Moment::default()
    }
}

fn reply(query: &str) -> String {
    answer(query, &saturday(), &Rates::default())
        .map(|row| row.title)
        .unwrap_or_default()
}

fn assert_replies(cases: &[(&str, &str)]) {
    for (query, expected) in cases {
        assert_eq!(reply(query), *expected, "query {query:?}");
    }
}

fn zone(key: &str, label: &str, offset: i64, short: &str) -> Zone {
    Zone {
        key: key.to_owned(),
        label: label.to_owned(),
        offset,
        short: short.to_owned(),
    }
}

fn launcher(catalog: Vec<Row>) -> State {
    State {
        home: "/me".to_owned(),
        assets: ".".to_owned(),
        data: ".".to_owned(),
        catalog,
        ..State::default()
    }
}

#[test]
fn everyday_phrasing_reaches_the_converter_and_calculator() {
    assert_replies(&[
        ("what is $12 to dkk", "83.87 DKK"),
        ("What’s $12 in danish kroner?", "83.87 DKK"),
        ("how much is $12 in DKK", "83.87 DKK"),
        ("how much dkk is $12", "83.87 DKK"),
        ("how many km are in 5 miles?", "8.04672 km"),
        ("how many minutes are in an hour", "60 min"),
        ("convert 32 f to c please", "0 °C"),
        ("what is 15% of 200", "30"),
        ("20% off 50", "40"),
        ("what is 12 times 8 plus 4", "100"),
        ("half of 90", "45"),
        ("square root of 144", "12"),
        ("hvad er 100 kr til euro", "13.38 EUR"),
    ]);
}

#[test]
fn the_clock_answers_here_and_in_other_cities() {
    assert_replies(&[
        ("what is the time", "18:55"),
        ("What time is it right now?", "18:55"),
        ("hvad er klokken", "18:55"),
        ("what is the date", "Saturday 26 December 2026"),
        ("what day is it tomorrow", "Sunday 27 December 2026"),
        ("what was yesterday", "Friday 25 December 2026"),
        ("what week is it", "Week 52"),
    ]);
    let there = Moment {
        short: "CET".to_owned(),
        zones: vec![
            zone("new york", "New York", -18000, "EST"),
            zone("india", "India", 19800, "GMT+5:30"),
            zone("tokyo", "Tokyo", 32400, "GMT+9"),
            zone("ldn", "London", 0, "GMT"),
            zone("sf", "San Francisco", -28800, "PST"),
        ],
        ..saturday()
    };
    let rates = Rates::default();
    let row = answer("what time is it in New York?", &there, &rates).expect("an answer");
    assert_eq!(row.title, "12:55");
    assert_eq!(row.card.right_note, "New York · EST · 6 hours behind");
    assert_eq!(row.card.left, "18:55");
    for (query, expected) in [
        ("time in india", "23:25"),
        ("what's the time in tokyo right now?", "02:55"),
        ("tokyo time", "02:55"),
        ("5pm ldn in sf", "09:00"),
        ("5pm in tokyo", "01:00"),
        ("9:30 am new york", "15:30"),
        ("what time is 9am sf in new york", "12:00"),
        ("time diff tokyo", "8 hours ahead"),
        ("time difference between sf and tokyo", "17 hours ahead"),
        ("time in 4 hours", "22:55"),
        ("time in 4 hours in tokyo", "06:55"),
        ("time in tokyo + 2 hours", "04:55"),
    ] {
        let title = answer(query, &there, &rates).map(|row| row.title);
        assert_eq!(title.as_deref(), Some(expected), "query {query:?}");
    }
}

#[test]
fn days_until_handles_names_weekdays_and_written_dates() {
    assert_replies(&[
        ("how many days until christmas", "364 days"),
        ("days until new year", "6 days"),
        ("days until friday", "6 days"),
        ("how long until 1 march", "65 days"),
        ("days until december 31st", "5 days"),
        ("days until 2027-01-01", "6 days"),
        ("days until 2020-01-01", ""),
        ("days until 30 february", ""),
    ]);
}

#[test]
fn everyday_sums_are_understood_as_they_are_said() {
    assert_replies(&[
        ("two plus two", "4"),
        ("twenty five times four", "100"),
        ("three hundred and five minus 5", "300"),
        ("5 squared", "25"),
        ("2 to the power of 10", "1024"),
        ("2 power 10", "1024"),
        ("square root of 625", "25"),
        ("cube root of 27", "3"),
        ("a third of 90", "30"),
        ("twice 21", "42"),
        ("10 mod 3", "1"),
        ("5!", "120"),
        ("1,000 + 1", "1001"),
        ("2(3+4)", "14"),
        ("5 x 3", "15"),
        ("average of 3, 5 and 10", "6"),
        ("max(3, 9)", "9"),
        ("sum of 1 2 3", ""),
        ("gcd(48, 18)", "6"),
        ("round(3.14159, 2)", "3.14"),
        ("sin(90 deg)", "1"),
        ("0.75 as a fraction", "3/4"),
        ("255 to hex", "0xff"),
        ("10 in binary", "0b1010"),
        ("100 + 10%", "110"),
        ("52% of 900", "468"),
        ("20 as % of 80", "25%"),
        ("what percent of 80 is 20", "25%"),
        ("what percentage is 20 of 80", "25%"),
        ("20 is what percent of 80", "25%"),
        ("percent change from 50 to 75", "50%"),
        ("increase 200 by 15%", "230"),
        ("add 5 to 10", "15"),
        ("subtract 5 from 10", "5"),
        ("divide 100 by 8", "12.5"),
        ("multiply 6 by 7", "42"),
        ("is 97 prime", "Yes"),
        ("is 91 a prime number", "No"),
        ("$120 split 4", "30.00 USD"),
        (
            "split a 480 kr dinner between 4 people with 10 percent tip",
            "132.00 DKK",
        ),
        ("split 300 kr between three friends", "100.00 DKK"),
        ("15% tip on $80", "92.00 USD"),
        ("$80 with 15% tip", "92.00 USD"),
        ("20% vat in 120", "20"),
        ("100 kr med moms", "125.00 DKK"),
        ("125 kr uden moms", "100.00 DKK"),
        ("$1000 at 5% for 10 years", "1628.89 USD"),
        ("12% of $321 in jpy", "6238.48 JPY"),
        ("half of 90 kr", "45.00 DKK"),
        ("hvad er 20 procent af 500 kr", "100.00 DKK"),
        ("kvadratroden af 81", "9"),
        ("8 dollars/hour in dkk", "55.91 DKK/h"),
        ("$50 per hour * 3 hours", "150.00 USD"),
    ]);
}

#[test]
fn units_combine_convert_and_explain_themselves() {
    assert_replies(&[
        ("5 ft 10 in in cm", "177.8 cm"),
        ("6'2\" to m", "1.8796 m"),
        ("two hours and 30 minutes in minutes", "150 min"),
        ("145 mins to timespan", "2 hours 25 minutes"),
        ("60 mph * 2 h", "120 mi"),
        ("300 km at 110 km/h", "2 hours 43 minutes 38 seconds"),
        ("1 TB at 100 Mbps", "22 hours 13 minutes 20 seconds"),
        ("5 km in 27 minutes", "11.11 km/h"),
        ("100 square meters in square feet", "1076.39104167 ft²"),
        ("2 m2 to cm2", "20000 cm²"),
        ("20 degrees in fahrenheit", "68 °F"),
        ("55 kwh in joules", "198000000 J"),
        ("10 miles", "16.09344 km"),
        ("$12", "83.87 DKK"),
        ("80 kg", "176.36980975 lb"),
        ("how many cups in a liter", "4.22675284 US cups"),
        ("2 rem in px", "32 px"),
        ("10ft in m", "3.048 m"),
    ]);
    let rates = Rates::default();
    let row = answer("what is $12 to dkk", &saturday(), &rates).expect("an answer");
    assert_eq!(row.card.left, "$12");
    assert_eq!(row.card.left_note, "US Dollar");
    assert_eq!(row.card.right, "83.87 kr");
    assert_eq!(row.card.right_note, "Danish Krone · ECB 24 Dec");
    let sum = answer("2+2", &saturday(), &rates).expect("an answer");
    assert_eq!(sum.card.right_note, "Four");
}

#[test]
fn dates_are_understood_as_they_are_said() {
    assert_replies(&[
        ("35 days ago", "Saturday 21 November 2026"),
        ("in 3 weeks", "Saturday 16 January 2027"),
        ("three weeks from now", "Saturday 16 January 2027"),
        ("monday in 3 weeks", "Monday 11 January 2027"),
        ("next friday", "Friday 1 January 2027"),
        ("last monday", "Monday 21 December 2026"),
        ("tomorrow at 9", "09:00"),
        ("today + 100 days", "Monday 5 April 2027"),
        ("what day is 24 december 2027", "Friday 24 December 2027"),
        (
            "what day was 11 september 2001",
            "Tuesday 11 September 2001",
        ),
        ("when is easter", "Sunday 28 March 2027"),
        ("5 workdays from now", "Friday 1 January 2027"),
        ("end of next month", "Sunday 31 January 2027"),
        ("hours until 9pm", "2.1 hours"),
        ("how long until 9pm", "2 hours 5 minutes"),
        ("in 90 minutes", "20:25"),
        ("weeks until christmas", "52 weeks"),
        ("days since 1 december", "25 days"),
        ("days between 1 june and 29 june", "28 days"),
        ("10pm to 2am", "4 hours"),
        ("how old is someone born on 3 may 1998", "28 years"),
        ("how old am i if i was born in 1998", "28 years"),
        ("week 44 2026", "26 Oct – 1 Nov"),
        ("what week is 3 may 2027", "Week 18"),
        ("how many days are left in the year", "6 days"),
        ("days left in this month", "6 days"),
        ("workdays until 1 february", "25 workdays"),
        ("om 3 uger", "Saturday 16 January 2027"),
        ("hvor mange dage er der til juleaften", "363 days"),
    ]);
}

#[test]
fn ordinary_searches_never_turn_into_answers() {
    for query in [
        "",
        "date",
        "week",
        "tokyo",
        "5 star",
        "7zip",
        "2 in 1",
        "1password",
        "3d",
        "photoshop",
        "open spotify",
        "notes from monday meeting",
        "may",
        "to do",
        "c++",
        "time machine",
        "what is love",
        "is it raining",
        "screen time",
        "calendar",
        "how to restart",
        "sleep",
        "the the",
        "in to in",
        "days until",
        "half of",
        "square root of cheese",
    ] {
        assert_eq!(reply(query), "", "query {query:?}");
    }
    let unknown = answer("what is the time", &Moment::default(), &Rates::default());
    assert!(unknown.is_none());
}

#[test]
fn system_commands_exist_here_and_destructive_ones_ask_first() {
    let rows = system_rows();
    assert!(rows.iter().any(|row| row.id == "system:shutdown"));
    assert!(rows.iter().any(|row| row.id == "system:lock"));
    for row in &rows {
        assert!(
            row.id == "system:lock" || system_argv(&row.id).len() >= 2,
            "{} has no command",
            row.id
        );
        assert_eq!(action_title(row), row.title);
    }
    for id in ["shutdown", "restart", "logout", "empty-trash"] {
        assert!(
            !system_warning(&format!("system:{id}")).is_empty(),
            "{id} asks first"
        );
    }
    for id in ["sleep", "lock", "mute", "trash"] {
        assert!(
            system_warning(&format!("system:{id}")).is_empty(),
            "{id} does not ask"
        );
    }
    let settings = Settings::default();
    assert_eq!(
        rank(&rows, "reboot", &settings, false)[0].id,
        "system:restart"
    );
    assert_eq!(
        rank(&rows, "shut down", &settings, false)[0].id,
        "system:shutdown"
    );
}

#[test]
fn commands_can_be_said_in_ordinary_words() {
    let mut s = launcher(builtins());
    s.catalog.extend(system_rows());
    s.catalog.push(Row {
        id: "/Applications/Spotify.app".to_owned(),
        title: "Spotify".to_owned(),
        kind: Kind::App,
        ..Row::default()
    });
    // Linux has no volume commands, so these sentences fall back to asking.
    let volume = |id| {
        if cfg!(target_os = "linux") { "ask" } else { id }
    };
    let mut cases = vec![
        ("turn off my mac", "system:shutdown"),
        ("Can you restart my computer?", "system:restart"),
        ("sluk min mac", "system:shutdown"),
        ("my mac is too loud", volume("system:volume-down")),
        ("turn it up please", volume("system:volume-up")),
        ("be quiet", volume("system:mute")),
        ("i want to take a note", "create"),
        ("what did i copy", "clipboard"),
        ("put this window on the left", "window:1"),
        ("make this window bigger", "window:9"),
        ("open spotify", "/Applications/Spotify.app"),
        ("please launch spotify for me", "/Applications/Spotify.app"),
        ("open my downloads", "/me/Downloads"),
        ("where is my tax report", "files"),
    ];
    if cfg!(target_os = "macos") {
        cases.push(("make it dark", "system:appearance"));
        cases.push(("turn off the screen", "system:displays"));
        cases.push(("empty the trash", "system:empty-trash"));
    }
    for (query, expected) in cases {
        s.query = query.to_owned();
        refresh(&mut s);
        assert_eq!(s.rows[0].id, expected, "query {query:?}");
    }
    assert!(s.rows.len() > 1);
    assert_eq!(s.rows[s.rows.len() - 1].kind, Kind::Fallback);
}

#[test]
fn a_sentence_nothing_understands_offers_other_places_to_ask() {
    let mut s = launcher(builtins());
    s.query = "why is the sky blue".to_owned();
    refresh(&mut s);
    assert_eq!(s.rows.len(), 3);
    assert!(s.rows.iter().all(|row| row.kind == Kind::Fallback));
    assert_eq!(s.rows[0].id, "ask");
    assert!(unread(&s));
    s.query = "sky".to_owned();
    refresh(&mut s);
    assert!(!unread(&s));
}

#[test]
fn a_suggested_reading_is_worked_out_here_and_never_runs_anything_risky() {
    let mut s = launcher(builtins());
    s.catalog.extend(system_rows());
    let query = "if i have 1000 kr and spend 300 how much is left";
    s.query = query.to_owned();
    finish_reader(&mut s, query, "calculate\t1000 kr - 300 kr\n");
    assert_eq!(s.rows[0].title, "700.00 DKK");
    assert_eq!(s.rows[0].card.left, "1000 kr - 300 kr");
    assert_eq!(s.rows[0].card.right, "700 kr");
    let query = "this is all too much today";
    s.query = query.to_owned();
    for (asked, reading) in [
        (query, "command\tShut Down"),
        (query, "command\tSleep"),
        ("an older question", "command\tTurn Volume Down"),
        (query, "nonsense"),
    ] {
        finish_reader(&mut s, asked, reading);
        assert_eq!(s.rows[0].kind, Kind::Fallback, "reading {reading:?}");
    }
}

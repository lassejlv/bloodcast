//! Measure search refreshes with a populated launcher, excluding catalog discovery and UI.
//! Run with `cargo test --release bench_search -- --ignored --nocapture --test-threads=1`.

use std::hint::black_box;
use std::time::{Duration, Instant};

use crate::app::bindings::Binding;
use crate::app::navigation::refresh;
use crate::app::state::{Page, State};
use crate::features::answers::questions::Moment;
use crate::features::desktop::system::system_rows;
use crate::features::desktop::windows::window_rows;
use crate::search::catalog::{Kind, Row, builtins};

const WARM_UP: Duration = Duration::from_millis(200);
const MEASURE: Duration = Duration::from_secs(1);

/// Times `work` for a while and returns what its last run counted.
fn measure(name: &str, mut work: impl FnMut() -> usize) -> usize {
    let warm = Instant::now();
    while warm.elapsed() < WARM_UP {
        black_box(work());
    }
    let mut runs = 0_u32;
    let started = Instant::now();
    loop {
        let count = black_box(work());
        runs += 1;
        let elapsed = started.elapsed();
        if elapsed >= MEASURE {
            println!("{name}: {:?} per run, {runs} runs", elapsed / runs);
            return count;
        }
    }
}

fn search_fixture() -> State {
    let mut s = State {
        home: "/home".into(),
        data: ".".into(),
        assets: ".".into(),
        catalog: builtins(),
        moment: Moment {
            now: 1_700_000_000,
            ..Moment::default()
        },
        ..State::default()
    };
    s.catalog.extend(system_rows());
    s.catalog.extend(window_rows());
    for i in 0..500 {
        let title = if i % 2 == 0 {
            format!("Project Editor {i}")
        } else {
            format!("Music Studio {i}")
        };
        let id = format!("/Applications/{title}.app");
        if i < 80 {
            s.settings.bindings.push(Binding {
                id: id.clone(),
                uses: i,
                ..Binding::default()
            });
        }
        s.catalog.push(Row {
            id,
            title,
            kind: Kind::App,
            ..Row::default()
        });
    }
    s
}

fn refreshed(s: &mut State) -> usize {
    refresh(s);
    black_box(s.rows.len())
}

#[test]
#[ignore = "benchmark"]
fn bench_search_typing() {
    let mut s = search_fixture();
    let count = measure("bench_search_typing", || {
        let mut count = 0;
        for query in ["p", "pr", "pro", "proj", "proje", "project"] {
            s.query = query.into();
            count += refreshed(&mut s);
        }
        count
    });
    // System and window commands differ between platforms.
    if cfg!(target_os = "linux") {
        assert_eq!(count, 1567);
    }
}

#[test]
#[ignore = "benchmark"]
fn bench_search_sentence() {
    let mut s = search_fixture();
    s.query = "please turn up the volume".into();
    let count = measure("bench_search_sentence", || refreshed(&mut s));
    if cfg!(target_os = "linux") {
        assert_eq!(count, 3);
    }
}

#[test]
#[ignore = "benchmark"]
fn bench_search_miss() {
    let mut s = search_fixture();
    s.query = "xyzzy".into();
    let count = measure("bench_search_miss", || refreshed(&mut s));
    assert_eq!(count, 3);
}

#[test]
#[ignore = "benchmark"]
fn bench_search_files() {
    let mut s = State {
        home: "/home".into(),
        data: ".".into(),
        assets: ".".into(),
        page: Page::Files,
        query: "report".into(),
        ..State::default()
    };
    for i in 0..5000 {
        let title = if i % 4 == 0 {
            format!("Report {i}.pdf")
        } else {
            format!("Photo {i}.jpg")
        };
        s.files.push(Row {
            id: format!("/home/{title}"),
            title,
            kind: Kind::File,
            ..Row::default()
        });
    }
    let count = measure("bench_search_files", || refreshed(&mut s));
    assert_eq!(count, 200);
}

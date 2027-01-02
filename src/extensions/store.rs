//! The extension store: bundled products, online search results and installing.

use crate::app::commands::open_path;
use crate::app::filters::filter_label;
use crate::app::jobs::now_ns;
use crate::app::native;
use crate::app::navigation::{navigate, refresh};
use crate::app::state::{Page, State};
use crate::app::toasts::{Tone, toast};
use crate::extensions::background::background_request;
use crate::extensions::manage::{extension_folder, forget_extension};
use crate::extensions::protocol::{Item, Reply, encode};
use crate::search::catalog::{Kind, Row};
use crate::search::ranking::rank;

/// How long the answer about updates counts.
const UPDATES_INTERVAL: u64 = 3600 * 1_000_000_000;

/// The store category of a bundled extension.
pub(crate) fn category(id: &str) -> String {
    match id {
        "random-color" | "px-to-rem-converter" => "Design",
        "number-formatter"
        | "unix-timestamp"
        | "decimal-2-time"
        | "list-randomizer"
        | "percentage-calculator"
        | "playback-duration-calculator"
        | "reading-time"
        | "thermo-convert"
        | "tip-calculator" => "Productivity",
        "climbing-grade-converter" | "dice-and-coin" => "Other",
        _ => "Developer Tools",
    }
    .to_owned()
}

pub(crate) fn store_request(s: &mut State, op: &str) {
    if !s.bridge {
        toast(
            s,
            Tone::Failure,
            "Extension support isn’t running. Restart Cuebar and try again.",
        );
        return;
    }
    if s.store_busy {
        return;
    }
    s.store_busy = true;
    s.outbox
        .push(format!(r#"{{"op":"{op}","id":{}}}"#, encode(&s.product)));
}

pub(crate) fn open_store(s: &mut State) {
    navigate(s, Page::Store);
    store_request(s, "store");
    query_market(s, false);
    refresh(s);
}

pub(crate) fn query_market(s: &mut State, more: bool) {
    if !s.bridge {
        return;
    }
    s.market_seq += 1;
    s.market_busy = false;
    s.market_error.clear();
    s.status.clear();
    s.market_more = false;
    s.image_offset = 0;
    if more {
        s.market_page += 1;
    } else {
        s.market.clear();
        s.market_page = 1;
    }
    if s.filter == 1 || filter_label(s) == "Bundled" {
        s.outbox.push(r#"{"op":"market-stop"}"#.to_owned());
        return;
    }
    s.market_busy = true;
    s.outbox.push(format!(
        r#"{{"op":"market","query":{},"seq":{},"page":{},"light":{}}}"#,
        encode(s.query.trim_ascii()),
        s.market_seq,
        s.market_page,
        s.settings.light
    ));
}

pub(crate) fn load_artwork(s: &mut State) {
    if (s.image_offset..s.image_offset + 6).contains(&s.selected) {
        return;
    }
    let start = s.selected;
    let ids: Vec<&str> = s
        .rows
        .iter()
        .skip(start as usize)
        .take(12)
        .filter(|row| row.remote)
        .map(|row| row.id.as_str())
        .collect();
    if ids.is_empty() {
        return;
    }
    let request = format!(
        r#"{{"op":"market-images","ids":{},"seq":{},"light":{}}}"#,
        encode(&ids),
        s.market_seq,
        s.settings.light
    );
    s.image_offset = start;
    s.outbox.push(request);
}

/// Asks Raycast which installed extensions have another release. Only the person installs one.
pub(crate) fn check_updates(s: &mut State) {
    let now = now_ns();
    if !s.bridge || now < s.updates_due {
        return;
    }
    s.updates_due = now + UPDATES_INTERVAL;
    s.outbox.push(r#"{"op":"updates"}"#.to_owned());
}

pub(crate) fn updates_response(s: &mut State, response: Reply) {
    if !response.error.is_empty() {
        s.updates_due = 0;
    }
    s.updates = response.items;
    if s.page == Page::Extensions {
        refresh_in_place(s);
    }
    refresh_store(s);
}

fn update_of<'a>(s: &'a State, folder: &str) -> Option<&'a Item> {
    s.updates.iter().find(|item| item.id == folder)
}

pub(crate) fn update_label(s: &State, folder: &str) -> Option<&'static str> {
    update_of(s, folder).map(|item| {
        if item.changed {
            "Reinstall Extension"
        } else {
            "Update Extension"
        }
    })
}

pub(crate) fn update_note(s: &State, folder: &str) -> Option<&'static str> {
    update_of(s, folder).map(|item| {
        if item.changed {
            "Reinstall Needed"
        } else {
            "Update Available"
        }
    })
}

pub(crate) fn refresh_store(s: &mut State) {
    if s.page == Page::Store || s.page == Page::Product {
        refresh_in_place(s);
    }
}

/// Refreshes the rows and keeps the same one selected.
pub(crate) fn refresh_in_place(s: &mut State) {
    let previous = s.selected;
    let id = s
        .rows
        .get(previous as usize)
        .map(|row| row.id.clone())
        .unwrap_or_default();
    refresh(s);
    if id == "more-results" && previous < s.rows.len() as u64 {
        s.selected = previous;
    } else if let Some(i) = s.rows.iter().position(|row| row.id == id) {
        s.selected = i as u64;
    }
}

pub(crate) fn market_response(s: &mut State, result: &Reply) {
    if result.topic == "release" {
        release_response(s, result);
        return;
    }
    if result.seq != s.market_seq || (s.page != Page::Store && s.page != Page::Product) {
        return;
    }
    if result.topic == "artwork" {
        for asset in &result.items {
            let Some(item) = s.market.iter_mut().find(|item| item.id == asset.id) else {
                continue;
            };
            if !asset.icon.is_empty() {
                item.icon = asset.icon.clone();
            }
            if !asset.avatar.is_empty() {
                item.avatar = asset.avatar.clone();
            }
        }
    } else {
        s.market_busy = false;
        s.market_more = result.more;
        s.market_error = result.error.clone();
        if !result.error.is_empty() {
            s.status = result.error.clone();
            if s.market_page > 1 {
                s.market_page -= 1;
                s.market_more = true;
                toast(s, Tone::Failure, "Couldn’t load more. Try again.");
            }
        }
        s.market.extend_from_slice(&result.items);
    }
    refresh_store(s);
}

fn release_response(s: &mut State, result: &Reply) {
    s.store_busy = false;
    if !result.error.is_empty() {
        toast(s, Tone::Failure, &result.error);
        return;
    }
    s.updates.retain(|item| item.id != result.id);
    if result.installed {
        // An update ended these. They start again with the new code.
        let running: Vec<String> = s
            .settings
            .background
            .iter()
            .filter(|id| extension_folder(id) == result.id)
            .cloned()
            .collect();
        for id in running {
            background_request(s, "refresh", &id, "");
        }
    } else {
        if s.page == Page::Product && s.store_filter == 1 {
            s.page = Page::Store;
            s.query = s.store_query.clone();
            s.filter = 1;
        }
        forget_extension(s, &result.id);
    }
    for item in s.market.iter_mut().filter(|item| item.id == result.id) {
        item.installed = result.installed;
        item.managed = result.installed;
    }
    toast(s, Tone::Success, &result.message);
    if s.page == Page::Extensions {
        refresh_in_place(s);
    }
    store_request(s, "store");
}

/// Whether the page shows online results instead of the local collection.
pub(crate) fn show_live(s: &State) -> bool {
    if s.page == Page::Product {
        return s.product_remote && s.market.iter().any(|item| item.id == s.product);
    }
    s.market_seq > 0
        && s.filter != 1
        && filter_label(s) != "Bundled"
        && (s.market_error.is_empty() || !s.market.is_empty())
}

pub(crate) fn store_list(s: &State) -> &[Item] {
    if show_live(s) { &s.market } else { &s.products }
}

pub(crate) fn store_rows(s: &State) -> Vec<Row> {
    let filter = filter_label(s);
    let mut list: Vec<Row> = Vec::new();
    for product in store_list(s) {
        if s.page == Page::Store {
            if matches_filter(s, product, &filter) {
                list.push(product_row(s, product, &filter));
            }
        } else if product.id == s.product {
            list.extend(product_details(s, product));
        }
    }
    if s.page == Page::Store && show_live(s) {
        if s.market_more {
            list.push(Row {
                id: "more-results".to_owned(),
                title: "Load More Extensions".to_owned(),
                kind: Kind::Product,
                icon: "arrow-down-circle".to_owned(),
                group: store_group(s, &filter),
                actions: vec!["Load More".to_owned()],
                ..Row::default()
            });
        }
        return list;
    }
    rank(&list, &s.query, &s.settings, false)
}

fn store_group(s: &State, filter: &str) -> String {
    if s.filter == 0 {
        "All Extensions"
    } else {
        filter
    }
    .to_owned()
}

fn matches_filter(s: &State, product: &Item, filter: &str) -> bool {
    let has = |list: &[String], name: &str| list.iter().any(|item| item == name);
    let platform = match s.market_platform {
        1 => Some("macOS"),
        2 => Some("Windows"),
        _ => None,
    };
    if !product.platforms.is_empty() && platform.is_some_and(|name| !has(&product.platforms, name))
    {
        return false;
    }
    if (s.filter == 1 && !product.installed) || (s.filter == 2 && product.installed) {
        return false;
    }
    if filter == "Bundled" {
        return !product.remote;
    }
    if s.filter < 3 {
        return true;
    }
    if product.categories.is_empty() {
        return category(&product.id) == filter;
    }
    let name = if filter == "Design" {
        "Design Tools"
    } else {
        filter
    };
    has(&product.categories, name)
}

fn product_actions(s: &State, product: &Item) -> Vec<String> {
    let installable = !product.installed && (!product.remote || product.available);
    let update = update_label(s, &product.id).filter(|_| product.installed);
    [
        (s.page == Page::Store, "Show Details"),
        (installable, "Install Extension"),
        (update.is_some(), update.unwrap_or_default()),
        (!product.store_url.is_empty(), "View on Raycast"),
        (!product.source.is_empty(), "View Source"),
        (product.installed, "Manage Extension"),
        (product.managed, "Uninstall Extension…"),
    ]
    .into_iter()
    .filter(|(offered, _)| *offered)
    .map(|(_, label)| label.to_owned())
    .collect()
}

fn product_row(s: &State, product: &Item, filter: &str) -> Row {
    Row {
        id: product.id.clone(),
        title: product.title.clone(),
        icon: product.icon.clone(),
        kind: Kind::Product,
        subtitle: product.subtitle.clone(),
        keywords: format!(
            "By {} {} {} {}",
            product.author,
            product.commands.join(" "),
            product.subtitle,
            category(&product.id)
        ),
        group: store_group(s, filter),
        actions: product_actions(s, product),
        info: if product.installed {
            update_note(s, &product.id)
                .unwrap_or("Installed")
                .to_owned()
        } else if product.downloads.is_empty() {
            product.author.clone()
        } else {
            product.downloads.clone()
        },
        remote: product.remote,
        avatar: product.avatar.clone(),
        ..Row::default()
    }
}

/// The installed commands of a product, then the product itself.
fn product_details(s: &State, product: &Item) -> Vec<Row> {
    let info = format!("By {}", product.author);
    let mut description = product.subtitle.clone();
    if !product.platforms.is_empty() {
        description.push_str("\n\nRaycast platforms: ");
        description.push_str(&product.platforms.join(", "));
    }
    if product.remote && product.commands.is_empty() {
        description.push_str("\n\nNo supported commands in this release.");
    } else {
        description.push_str("\n\nCommands\n");
        description.push_str(&product.commands.join("\n"));
    }
    let mut list: Vec<Row> = Vec::new();
    if product.installed {
        let prefix = format!("{}/", product.id);
        list.extend(
            s.catalog
                .iter()
                .filter(|row| row.kind == Kind::Extension && row.id.starts_with(&prefix))
                .map(|row| Row {
                    group: "Commands".to_owned(),
                    preview: description.clone(),
                    info: info.clone(),
                    subtitle: String::new(),
                    ..row.clone()
                }),
        );
    }
    list.push(Row {
        id: product.id.clone(),
        title: product.title.clone(),
        icon: product.icon.clone(),
        kind: Kind::Product,
        preview: description,
        group: "Extension".to_owned(),
        info,
        actions: product_actions(s, product),
        remote: product.remote,
        ..Row::default()
    });
    list
}

pub(crate) fn store_action(s: &mut State, row: &Row, label: &str) {
    if s.store_busy {
        return;
    }
    if label == "Load More" {
        query_market(s, true);
        return;
    }
    s.product = row.id.clone();
    s.product_remote = row.remote;
    if label == "Show Details" {
        s.store_query = s.query.clone();
        s.store_filter = s.filter;
        navigate(s, Page::Product);
        return;
    }
    let product = store_list(s).iter().find(|product| product.id == row.id);
    match label {
        "View Source" | "View on Raycast" => {
            let url = product.map_or("", |product| {
                if label == "View Source" {
                    &product.source
                } else {
                    &product.store_url
                }
            });
            if !url.starts_with("https://") || !open_path(url, false, false) {
                toast(s, Tone::Failure, "Couldn’t open this link");
            }
        }
        "Install Extension" => {
            let owner = product
                .map(|product| product.store_url.clone())
                .unwrap_or_default();
            install(s, row, &owner);
        }
        "Update Extension" | "Reinstall Extension" => update_extension(s, &row.id, &row.title),
        "Uninstall Extension…" => uninstall(s, row),
        _ => {}
    }
}

fn install(s: &mut State, row: &Row, owner: &str) {
    let source = if row.remote {
        "Download this extension from Raycast? Some Raycast APIs may not work in Cuebar."
    } else {
        "This adds the bundled Raycast extension."
    };
    let title = format!("Install {}?", row.title);
    let message = format!(
        "{source} Its commands can access your files, clipboard and network when you run them."
    );
    if native::confirm(title.as_bytes(), message.as_bytes(), b"Install", 0) != 1 {
        return;
    }
    if row.remote {
        toast(s, Tone::Working, &format!("Installing {}…", row.title));
        s.store_busy = true;
        s.outbox.push(format!(
            r#"{{"op":"remote-install","id":{},"owner":{}}}"#,
            encode(&row.id),
            encode(owner)
        ));
    } else {
        store_request(s, "install");
    }
}

pub(crate) fn update_extension(s: &mut State, folder: &str, title: &str) {
    let Some(item) = update_of(s, folder).filter(|_| !s.store_busy) else {
        return;
    };
    let (verb, doing, reason) = if item.changed {
        (
            "Reinstall",
            "Reinstalling",
            "Its code has changed since it was installed, so it doesn’t run. This replaces it with the release from Raycast.",
        )
    } else {
        (
            "Update",
            "Updating",
            "This downloads the newest release from Raycast.",
        )
    };
    let question = format!("{verb} {title}?");
    let message = format!(
        "{reason} Its commands can access your files, clipboard and network when you run them. Settings, sign-ins and storage are kept."
    );
    if native::confirm(question.as_bytes(), message.as_bytes(), verb.as_bytes(), 0) != 1 {
        return;
    }
    toast(s, Tone::Working, &format!("{doing} {title}…"));
    s.store_busy = true;
    s.outbox.push(format!(
        r#"{{"op":"remote-update","id":{}}}"#,
        encode(folder)
    ));
}

fn uninstall(s: &mut State, row: &Row) {
    let title = format!("Uninstall {}?", row.title);
    let message =
        "Remove these commands from Cuebar? Your extension settings and storage will be kept.";
    if native::confirm(title.as_bytes(), message.as_bytes(), b"Uninstall", 1) != 1 {
        return;
    }
    if row.remote {
        s.store_busy = true;
        s.outbox.push(format!(
            r#"{{"op":"remote-uninstall","id":{}}}"#,
            encode(&row.id)
        ));
    } else {
        store_request(s, "uninstall");
    }
}

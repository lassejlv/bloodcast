//! Finds installed extensions by reading their manifests.

use std::collections::HashMap;
use std::fs::{self, File, Metadata};
use std::io::{self, Read};

use serde::Deserialize;

use crate::app::native::{draws_pages, path_in};
use crate::app::state::State;
use crate::extensions::background::interval_seconds;
use crate::extensions::manage::adopt;
use crate::search::catalog::{Argument, Choice, Kind, Row};

const MANIFEST_LIMIT: u64 = 1_000_000;

const SOURCE_SUFFIXES: [&str; 8] = [
    ".tsx",
    ".ts",
    ".jsx",
    ".js",
    "/index.tsx",
    "/index.ts",
    "/index.jsx",
    "/index.js",
];

#[derive(Debug, Clone, Deserialize)]
pub(crate) struct Manifest {
    pub(crate) title: String,
    #[serde(default)]
    pub(crate) icon: String,
    pub(crate) commands: Vec<ManifestCommand>,
}

#[derive(Debug, Clone, Deserialize)]
pub(crate) struct ManifestCommand {
    pub(crate) name: String,
    pub(crate) title: String,
    pub(crate) mode: String,
    #[serde(default)]
    pub(crate) icon: String,
    #[serde(default)]
    pub(crate) interval: String,
    #[serde(default)]
    pub(crate) arguments: Vec<ManifestArg>,
}

#[derive(Debug, Clone, Deserialize)]
pub(crate) struct ManifestArg {
    pub(crate) name: String,
    #[serde(rename = "type")]
    pub(crate) kind: String,
    #[serde(default)]
    pub(crate) placeholder: String,
    #[serde(default)]
    pub(crate) required: bool,
    #[serde(default)]
    pub(crate) data: Vec<Choice>,
}

/// Whether anything stands at `path`. A dangling link counts.
fn exists(path: &str) -> bool {
    fs::symlink_metadata(path).is_ok()
}

/// Reads a regular file of at most `limit` bytes. `meta` decides whether links are followed.
pub(crate) fn read_regular_bounded(
    path: &str,
    meta: io::Result<Metadata>,
    limit: u64,
) -> Option<Vec<u8>> {
    meta.ok()
        .filter(|meta| meta.is_file() && meta.len() <= limit)?;
    let mut bytes = Vec::new();
    File::open(path)
        .ok()?
        .take(limit + 1)
        .read_to_end(&mut bytes)
        .ok()?;
    (bytes.len() as u64 <= limit).then_some(bytes)
}

pub(crate) fn discover(s: &mut State) {
    if !s.settings.extensions {
        adopt(s, Vec::new());
        s.catalog
            .retain(|row| row.id != "store" && row.id != "extensions");
        return;
    }
    let root = path_in(&s.data, "extensions");
    let mut names: Vec<String> = fs::read_dir(&root)
        .into_iter()
        .flatten()
        .flatten()
        .filter(|entry| entry.file_type().is_ok_and(|kind| kind.is_dir()))
        .filter_map(|entry| entry.file_name().into_string().ok())
        .filter(|name| !name.starts_with('.'))
        .collect();
    names.sort();
    let found = names
        .iter()
        .flat_map(|name| command_rows(&s.data, &root, name))
        .collect();
    adopt(s, found);
}

fn command_rows(data: &str, root: &str, name: &str) -> Vec<Row> {
    let folder = path_in(root, name);
    let release = exists(&path_in(&folder, ".bloodcast-release"));
    let path = path_in(&folder, "package.json");
    let Some(manifest) = read_regular_bounded(&path, fs::metadata(&path), MANIFEST_LIMIT)
        .and_then(|bytes| serde_json::from_slice::<Manifest>(&bytes).ok())
    else {
        return Vec::new();
    };
    let notes: HashMap<String, String> =
        fs::read_to_string(path_in(data, &format!("storage/{name}/metadata.json")))
            .ok()
            .and_then(|text| serde_json::from_str(&text).ok())
            .unwrap_or_default();
    manifest
        .commands
        .iter()
        .filter(|command| is_supported(command) && has_source(&folder, &command.name, release))
        .map(|command| Row {
            id: format!("{name}/{}", command.name),
            title: command.title.clone(),
            subtitle: notes.get(&command.name).unwrap_or(&manifest.title).clone(),
            icon: icon_path(&folder, &manifest, command),
            keywords: manifest.title.clone(),
            kind: Kind::Extension,
            fields: argument_fields(&command.arguments),
            no_view: command.mode == "no-view",
            bar: command.mode == "menu-bar",
            every: if command.mode == "view" {
                0
            } else {
                interval_seconds(&command.interval)
            },
            ..Row::default()
        })
        .collect()
}

fn is_supported(command: &ManifestCommand) -> bool {
    let mode = match command.mode.as_str() {
        "view" | "no-view" => true,
        "menu-bar" => draws_pages(),
        _ => false,
    };
    let name = &command.name;
    mode && !name.is_empty() && !name.contains(['/', '\\']) && !name.starts_with('.')
}

fn has_source(folder: &str, name: &str, release: bool) -> bool {
    SOURCE_SUFFIXES
        .iter()
        .any(|suffix| exists(&path_in(folder, &format!("src/{name}{suffix}"))))
        || (release && exists(&path_in(folder, &format!("{name}.js"))))
}

fn icon_path(folder: &str, manifest: &Manifest, command: &ManifestCommand) -> String {
    let icon = if command.icon.is_empty() {
        &manifest.icon
    } else {
        &command.icon
    };
    let asset = path_in(folder, &format!("assets/{icon}"));
    if icon.is_empty() || icon.contains("..") || !exists(&asset) {
        return String::new();
    }
    asset
}

fn argument_fields(arguments: &[ManifestArg]) -> Vec<Argument> {
    arguments
        .iter()
        .filter(|arg| matches!(arg.kind.as_str(), "text" | "password" | "dropdown"))
        .map(|arg| Argument {
            name: arg.name.clone(),
            placeholder: if arg.placeholder.is_empty() {
                arg.name.clone()
            } else {
                arg.placeholder.clone()
            },
            required: arg.required,
            kind: arg.kind.clone(),
            choices: arg.data.clone(),
        })
        .collect()
}

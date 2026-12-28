//! Model and effort choices for the Codex and Claude command line tools.

use std::fs;

use serde::Deserialize;

use crate::app::native::path_in;
use crate::app::state::State;
use crate::extensions::discovery::read_regular_bounded;
use crate::search::catalog::Settings;

const CATALOG_LIMIT: u64 = 4_194_304;

/// Looks up one environment variable. Tests pass their own values.
pub(crate) type Env<'a> = &'a dyn Fn(&str) -> Option<String>;

pub(crate) fn system_env(name: &str) -> Option<String> {
    std::env::var(name).ok()
}

/// Whether an ID can be stored and passed to a CLI. Store model IDs, never menu positions.
pub(crate) fn valid_model(id: &str) -> bool {
    !id.is_empty()
        && id.len() <= 256
        && !id.starts_with('-')
        && id != "Automatic"
        && id.bytes().all(|c| (33..=126).contains(&c))
}

pub(crate) fn select_model(s: &mut State, code: u32, text: &str) {
    let model = match text.trim_ascii() {
        "Automatic" => "",
        model => model,
    };
    if !model.is_empty() && !valid_model(model) {
        return;
    }
    let saved = match code {
        42 => &mut s.settings.codex_model,
        43 => &mut s.settings.claude_model,
        _ => return,
    };
    if saved != model {
        *saved = model.to_owned();
        s.save = true;
    }
}

/// The saved model, or the one from the environment. An empty answer omits `--model`.
pub(crate) fn cli_model(settings: &Settings, provider: &str, env: Env) -> String {
    let saved = if provider == "codex" {
        &settings.codex_model
    } else {
        &settings.claude_model
    };
    if valid_model(saved) {
        return saved.clone();
    }
    env(&format!("BLOODCAST_{}_MODEL", provider.to_uppercase()))
        .filter(|value| valid_model(value))
        .unwrap_or_default()
}

/// Both CLIs take these levels. Settings pickers use the index plus one, with zero for Automatic.
pub(crate) fn efforts() -> Vec<String> {
    ["low", "medium", "high", "xhigh", "max"]
        .map(String::from)
        .to_vec()
}

pub(crate) fn effort_index(id: &str) -> u32 {
    (1..)
        .zip(efforts())
        .find_map(|(index, effort)| (effort == id).then_some(index))
        .unwrap_or(0)
}

pub(crate) fn select_effort(s: &mut State, code: u32, index: u64) {
    let ids = efforts();
    if index > ids.len() as u64 {
        return;
    }
    let effort = if index == 0 {
        String::new()
    } else {
        ids[index as usize - 1].clone()
    };
    if code == 44 {
        s.settings.codex_effort = effort;
    } else {
        s.settings.claude_effort = effort;
    }
    s.save = true;
}

pub(crate) fn cli_effort(settings: &Settings, provider: &str) -> String {
    let saved = if provider == "codex" {
        &settings.codex_effort
    } else {
        &settings.claude_effort
    };
    if efforts().contains(saved) {
        saved.clone()
    } else {
        String::new()
    }
}

#[derive(Debug, Clone, Deserialize)]
pub(crate) struct CodexModel {
    pub(crate) slug: String,
    pub(crate) visibility: String,
}

#[derive(Debug, Clone, Deserialize)]
pub(crate) struct CodexCatalog {
    pub(crate) models: Vec<CodexModel>,
}

/// The visible model names from the CLI's local catalog. Missing and older catalogs fall back
/// to suggestions without launching a CLI in Settings.
pub(crate) fn codex_models(home: &str) -> Vec<String> {
    codex_models_with(home, &system_env)
}

pub(crate) fn codex_models_with(home: &str, env: Env) -> Vec<String> {
    let dir = env("CODEX_HOME")
        .filter(|dir| !dir.is_empty())
        .unwrap_or_else(|| path_in(home, ".codex"));
    let path = path_in(&dir, "models_cache.json");
    let catalog = read_regular_bounded(&path, fs::symlink_metadata(&path), CATALOG_LIMIT)
        .and_then(|bytes| serde_json::from_slice::<CodexCatalog>(&bytes).ok());
    let mut ids: Vec<String> = Vec::new();
    for model in catalog.into_iter().flat_map(|catalog| catalog.models) {
        if model.visibility == "list" && valid_model(&model.slug) && !ids.contains(&model.slug) {
            ids.push(model.slug);
            if ids.len() == 100 {
                break;
            }
        }
    }
    if ids.is_empty() {
        return ["gpt-6.3-astra", "gpt-6.2-sol", "gpt-6-luna", "gpt-5.5"]
            .map(String::from)
            .to_vec();
    }
    ids
}

/// Native pickers take the selected ID on the first line and suggestions below.
pub(crate) fn model_menu(saved: &str, suggestions: &[String]) -> String {
    let selected = if valid_model(saved) { saved } else { "" };
    let mut lines = vec![selected];
    if !selected.is_empty() && !suggestions.iter().any(|id| id == selected) {
        lines.push(selected);
    }
    lines.extend(suggestions.iter().map(String::as_str));
    lines.join("\n")
}

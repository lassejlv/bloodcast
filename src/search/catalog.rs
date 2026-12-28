use serde::{Deserialize, Serialize};

use crate::app::bindings::Binding;
use crate::features::answers::questions::Card;
use crate::features::emoji::picker::EmojiUse;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub(crate) enum Kind {
    App,
    File,
    Folder,
    Web,
    Copy,
    Extension,
    Result,
    #[default]
    Command,
    Note,
    Clip,
    Product,
    Snippet,
    Quicklink,
    Prompt,
    Target,
    Emoji,
    Fallback,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub(crate) struct Argument {
    pub(crate) name: String,
    pub(crate) placeholder: String,
    pub(crate) required: bool,
    #[serde(rename = "type", default = "text_field")]
    pub(crate) kind: String,
    #[serde(rename = "data", default)]
    pub(crate) choices: Vec<Choice>,
}

impl Default for Argument {
    fn default() -> Self {
        Self {
            name: String::new(),
            placeholder: String::new(),
            required: false,
            kind: text_field(),
            choices: Vec::new(),
        }
    }
}

fn text_field() -> String {
    "text".into()
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub(crate) struct Choice {
    pub(crate) title: String,
    pub(crate) value: String,
}

#[derive(Debug, Clone)]
pub(crate) struct Row {
    pub(crate) id: String,
    pub(crate) title: String,
    pub(crate) kind: Kind,
    pub(crate) subtitle: String,
    pub(crate) icon: String,
    pub(crate) keywords: String,
    pub(crate) actions: Vec<String>,
    pub(crate) fields: Vec<Argument>,
    pub(crate) group: String,
    pub(crate) priority: u64,
    pub(crate) preview: String,
    pub(crate) info: String,
    pub(crate) window_action: u32,
    pub(crate) target_index: u32,
    pub(crate) avatar: String,
    pub(crate) remote: bool,
    pub(crate) no_view: bool,
    pub(crate) bar: bool,
    pub(crate) every: u64,
    pub(crate) removable: bool,
    pub(crate) card: Card,
}

impl Default for Row {
    fn default() -> Self {
        Self {
            id: String::new(),
            title: String::new(),
            kind: Kind::Command,
            subtitle: String::new(),
            icon: "command".into(),
            keywords: String::new(),
            actions: Vec::new(),
            fields: Vec::new(),
            group: String::new(),
            priority: 0,
            preview: String::new(),
            info: String::new(),
            window_action: 0,
            target_index: 0,
            avatar: String::new(),
            remote: false,
            no_view: false,
            bar: false,
            every: 0,
            removable: false,
            card: Card::default(),
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(default)]
pub(crate) struct Settings {
    pub(crate) favorites: Vec<String>,
    pub(crate) recent: Vec<String>,
    pub(crate) glass: bool,
    pub(crate) light: bool,
    pub(crate) compact: bool,
    pub(crate) expand_snippets: bool,
    pub(crate) replace_spotlight: bool,
    pub(crate) menu_bar: bool,
    pub(crate) history: bool,
    pub(crate) ask_provider: String,
    pub(crate) codex_model: String,
    pub(crate) claude_model: String,
    pub(crate) codex_effort: String,
    pub(crate) claude_effort: String,
    pub(crate) onboarded: bool,
    pub(crate) extensions: bool,
    pub(crate) pinned_notes: Vec<String>,
    pub(crate) bindings: Vec<Binding>,
    pub(crate) background: Vec<String>,
    pub(crate) disabled: Vec<String>,
    pub(crate) encrypted: bool,
    pub(crate) emoji: Vec<EmojiUse>,
    pub(crate) skin_tone: u64,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            favorites: Vec::new(),
            recent: Vec::new(),
            glass: true,
            light: false,
            compact: false,
            expand_snippets: true,
            replace_spotlight: false,
            menu_bar: true,
            history: false,
            ask_provider: String::new(),
            codex_model: String::new(),
            claude_model: String::new(),
            codex_effort: String::new(),
            claude_effort: String::new(),
            onboarded: false,
            extensions: true,
            pinned_notes: Vec::new(),
            bindings: Vec::new(),
            background: Vec::new(),
            disabled: Vec::new(),
            encrypted: false,
            emoji: Vec::new(),
            skin_tone: 0,
        }
    }
}

pub(crate) fn builtins() -> Vec<Row> {
    [
        (
            "store",
            "Store",
            "store",
            "raycast marketplace extensions install",
        ),
        (
            "ai",
            "Ask AI",
            "sparkles",
            "chat local apple intelligence ollama assistant codex claude code cli",
        ),
        (
            "windows",
            "Window Management",
            "monitor",
            "snap tiles resize screen",
        ),
        (
            "switch",
            "Switch Windows",
            "window",
            "running apps switcher focus open windows",
        ),
        (
            "switch-apps",
            "Switch Applications",
            "monitor",
            "running apps switcher focus",
        ),
        (
            "bindings",
            "Manage Hotkeys and Aliases",
            "keyboard",
            "shortcuts keybindings",
        ),
        (
            "snippets",
            "Search Snippets",
            "text-box",
            "text expansion templates",
        ),
        (
            "create-snippet",
            "Create Snippet",
            "pen",
            "new text expansion",
        ),
        (
            "quicklinks",
            "Search Quicklinks",
            "link",
            "bookmarks websites",
        ),
        (
            "create-quicklink",
            "Create Quicklink",
            "plus",
            "new bookmark url",
        ),
        (
            "create-ai-command",
            "Create AI Command",
            "sparkles",
            "new custom prompt ai",
        ),
        (
            "rates",
            "Refresh Exchange Rates",
            "currency-sign",
            "currency ECB money",
        ),
        (
            "vault",
            "Encrypted Clipboard History",
            "lock",
            "save clipboard persistence",
        ),
        ("files", "Search Files", "folder", "finder browse folders"),
        ("clipboard", "Clipboard History", "clipboard", "paste copy"),
        (
            "notes",
            "Search Notes",
            "notebook",
            "bloodcast notes browse markdown",
        ),
        ("create", "Create Note", "pen", "new note write"),
        ("daily", "Create Daily Note", "note", "journal today"),
        (
            "toggle-notes",
            "Bloodcast Notes",
            "notebook",
            "raycast notes latest",
        ),
        (
            "extensions",
            "Manage Extensions",
            "layers",
            "raycast install plugins",
        ),
        (
            "emoji",
            "Search Emoji & Symbols",
            "emoji-smile",
            "emoticon smiley picker character",
        ),
        ("calculator", "Calculator", "calculator", "math calculate"),
        ("settings", "Bloodcast Settings", "settings", "preferences"),
        (
            "refresh",
            "Refresh Applications and Extensions",
            "rotate-cw",
            "reload index",
        ),
        (
            "welcome",
            "Welcome to Bloodcast",
            "command",
            "onboarding setup guide",
        ),
        ("quit", "Quit Bloodcast", "power", "exit"),
    ]
    .into_iter()
    .map(|(id, title, icon, keywords)| Row {
        id: id.into(),
        title: title.into(),
        icon: icon.into(),
        keywords: keywords.into(),
        ..Row::default()
    })
    .collect()
}

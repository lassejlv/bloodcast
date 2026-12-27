use crate::app::state::{Page, State};

pub(crate) fn filters(page: Page) -> Vec<String> {
    let labels: &[&str] = match page {
        Page::Clipboard => &[
            "All Types",
            "Text",
            "Links",
            "Emails",
            "Colors",
            "Pinned",
            "Images",
            "Files",
        ],
        Page::Store => &[
            "All Categories",
            "Installed",
            "Available",
            "Developer Tools",
            "Design",
            "Productivity",
            "Other",
            "Applications",
            "Communication",
            "Data",
            "Finance",
            "Fun",
            "Media",
            "Security",
            "System",
            "Web",
            "AI Extensions",
            "Bundled",
        ],
        Page::Emoji => &[
            "All Categories",
            "Smileys & People",
            "Animals & Nature",
            "Food & Drink",
            "Activity",
            "Travel & Places",
            "Objects",
            "Symbols",
            "Flags",
            "Arrows",
            "Currency",
            "Math",
            "Punctuation",
            "Keys",
        ],
        Page::Home => &["All", "Applications", "Commands"],
        Page::Files => &["All Types", "Files", "Folders"],
        Page::Switcher => &["All Windows", "Applications", "Minimized"],
        Page::Notes => &["All Notes", "Pinned"],
        _ => &[],
    };
    labels.iter().copied().map(String::from).collect()
}

pub(crate) fn filter_label(s: &State) -> String {
    if s.page == Page::Plugin {
        return s
            .view
            .choices
            .get(s.view.choice as usize)
            .cloned()
            .unwrap_or_default();
    }
    filters(s.page)
        .get(s.filter as usize)
        .cloned()
        .unwrap_or_default()
}

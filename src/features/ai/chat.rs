//! Ask AI conversations: their memory, the prompt built from them and the built-in AI commands.

use crate::app::jobs::now_ns;
use crate::app::state::State;
use crate::features::ai::assistant::provider_name;
use crate::search::catalog::Row;

/// One exchange in an Ask AI conversation. `title` is what the user sees and `question` is what
/// was sent.
#[derive(Debug, Clone, Default)]
pub(crate) struct Turn {
    pub(crate) title: String,
    pub(crate) question: String,
    pub(crate) answer: String,
    pub(crate) provider: String,
}

/// Chats only live in memory, so cap how much they can hold.
pub(crate) fn chat_turns() -> u64 {
    40
}

/// A chat left alone this long, in nanoseconds, starts over.
pub(crate) fn chat_lifetime() -> u64 {
    1_800_000_000_000
}

/// Drops the conversation once it has gone stale, so an old topic doesn't follow a new question.
pub(crate) fn expire_chat(s: &mut State) {
    expire_chat_at(s, now_ns());
}

pub(crate) fn expire_chat_at(s: &mut State, now: u64) {
    if s.chat.is_empty() || s.asking {
        return;
    }
    if now.saturating_sub(s.chat_at) > chat_lifetime() {
        clear_chat(s);
    }
}

pub(crate) fn clear_chat(s: &mut State) {
    s.chat.clear();
    s.chat_paste = 0;
    s.answer.clear();
}

#[derive(Debug, Clone, Default)]
pub(crate) struct AiCommand {
    pub(crate) id: String,
    pub(crate) title: String,
    pub(crate) keywords: String,
    pub(crate) instruction: String,
    /// The answer replaces the selection, so Return pastes it back.
    pub(crate) replaces: bool,
}

pub(crate) fn ai_commands() -> Vec<AiCommand> {
    const KEEP: &str = "Keep its meaning and language. Reply with only the rewritten text, without quotes or commentary.";
    let rewrite = |id: &str, title: &str, keywords: &str, instruction: &str| AiCommand {
        id: id.to_owned(),
        title: title.to_owned(),
        keywords: keywords.to_owned(),
        instruction: format!("{instruction} {KEEP}"),
        replaces: true,
    };
    let explain = |id: &str, title: &str, keywords: &str, instruction: &str| AiCommand {
        id: id.to_owned(),
        title: title.to_owned(),
        keywords: keywords.to_owned(),
        instruction: instruction.to_owned(),
        replaces: false,
    };
    vec![
        rewrite(
            "ai:fix",
            "Fix Spelling and Grammar",
            "ai correct typos proofread",
            "Fix the spelling and grammar of the text below. Change nothing else.",
        ),
        rewrite(
            "ai:improve",
            "Improve Writing",
            "ai rewrite clearer edit",
            "Improve the writing of the text below so it reads clearly and naturally.",
        ),
        rewrite(
            "ai:professional",
            "Change Tone to Professional",
            "ai rewrite formal business",
            "Rewrite the text below in a professional tone.",
        ),
        rewrite(
            "ai:friendly",
            "Change Tone to Friendly",
            "ai rewrite casual warm",
            "Rewrite the text below in a friendly tone.",
        ),
        rewrite(
            "ai:shorter",
            "Make Shorter",
            "ai rewrite concise shorten",
            "Make the text below shorter while keeping what matters.",
        ),
        explain(
            "ai:summarize",
            "Summarize",
            "ai summary tldr",
            "Summarize the text below in a few short sentences, in the same language.",
        ),
        explain(
            "ai:explain",
            "Explain This in Simple Terms",
            "ai explain simplify eli5",
            "Explain the text below in simple terms, in the same language.",
        ),
        explain(
            "ai:bugs",
            "Find Bugs in Code",
            "ai code review debug",
            "Find bugs in the code below. List each problem with a short fix. Say so if you find none.",
        ),
    ]
}

pub(crate) fn ai_command_rows() -> Vec<Row> {
    ai_commands()
        .into_iter()
        .map(|command| Row {
            id: command.id,
            title: command.title,
            subtitle: "AI Command".to_owned(),
            icon: "sparkles".to_owned(),
            keywords: command.keywords,
            ..Row::default()
        })
        .collect()
}

pub(crate) fn find_ai_command(id: &str) -> Option<AiCommand> {
    ai_commands().into_iter().find(|command| command.id == id)
}

/// Folds earlier turns into the prompt so every provider gets the context without a messages API.
///
/// The last two turns go in nearly whole and older ones shrink, all within a fixed budget, so a
/// long chat costs about the same per message as a short one.
pub(crate) fn chat_prompt(chat: &[Turn], question: &str, budget: u64, limit: u64) -> String {
    const HEAD: &str = "This is a conversation between a user and an assistant. Earlier messages may be shortened. Reply to the user's last message.\n\n";
    let tail = format!("User: {question}");
    let fixed = (HEAD.len() + tail.len()) as u64;
    if chat.is_empty() || fixed >= limit {
        return question.to_owned();
    }
    let room = budget.min(limit - fixed);
    let mut used = 0;
    let mut kept: Vec<String> = Vec::new();
    for (age, turn) in chat.iter().rev().enumerate() {
        let (asked, answered) = if age < 2 { (1500, 2000) } else { (200, 300) };
        let block = format!(
            "User: {}\n\nAssistant: {}\n\n",
            excerpt(&turn.question, asked),
            excerpt(&turn.answer, answered)
        );
        used += block.len() as u64;
        if used > room {
            break;
        }
        kept.push(block);
    }
    let mut out = HEAD.to_owned();
    out.extend(kept.into_iter().rev());
    out.push_str(&tail);
    out
}

/// How much earlier conversation a provider gets. Apple's on-device model has a small context
/// window.
pub(crate) fn history_budget(provider: &str) -> u64 {
    if provider == "apple" { 2500 } else { 6000 }
}

/// The whole prompt, matching what the bridge accepts.
pub(crate) fn prompt_limit(provider: &str) -> u64 {
    if provider == "apple" { 6000 } else { 16000 }
}

/// The conversation shown in the detail pane, with the pending question while waiting.
pub(crate) fn transcript(s: &State) -> String {
    let entry = |title: &str, provider: &str, answer: &str| {
        format!("You\n{title}\n\n{}\n{answer}", provider_name(provider))
    };
    let mut entries: Vec<String> = s
        .chat
        .iter()
        .map(|turn| entry(&turn.title, &turn.provider, &turn.answer))
        .collect();
    if s.asking {
        entries.push(entry(&s.asked_title, &s.chat_provider, "Thinking…"));
    }
    entries.join("\n\n\n")
}

pub(crate) fn chat_note(s: &State) -> String {
    let title = s
        .chat
        .first()
        .and_then(|turn| turn.title.split('\n').next())
        .unwrap_or_default();
    format!("{title}\n\n{}", transcript(s))
}

/// Cuts long selections in what the user sees. The full text still goes to the model.
pub(crate) fn excerpt(text: &str, limit: u64) -> String {
    let trimmed = text.trim_ascii();
    if trimmed.len() as u64 <= limit {
        return trimmed.to_owned();
    }
    let end = trimmed.floor_char_boundary(limit as usize);
    format!("{}…", &trimmed[..end])
}

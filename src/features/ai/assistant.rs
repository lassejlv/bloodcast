//! Ask AI: picking a provider, sending questions and showing answers.

use std::fs;

use crate::app::commands::missing_selection;
use crate::app::jobs::{Job, helper_path, now_ns, request_job};
use crate::app::native::{self, path_in};
use crate::app::navigation::{navigate, refresh};
use crate::app::state::{Page, State};
use crate::app::toasts::{Tone, toast};
use crate::extensions::protocol::encode;
use crate::features::ai::chat::{
    Turn, chat_note, chat_prompt, chat_turns, clear_chat, excerpt, find_ai_command, history_budget,
    prompt_limit, transcript,
};
use crate::features::ai::cli_assistant::{cli_job, cli_path};
use crate::features::ai::cli_models::system_env;
use crate::features::saved::notes::edit_note;
use crate::features::saved::shortcuts::selected_text;
use crate::search::catalog::{Row, Settings};

const PASTE_CAPABILITY: u32 = 16;

/// Settings pickers use these indices. Persist the provider ID, never its position.
pub(crate) fn providers() -> Vec<String> {
    ["apple", "ollama", "codex", "claude", "openai", "anthropic"]
        .map(String::from)
        .to_vec()
}

pub(crate) fn provider_name(id: &str) -> String {
    match id {
        "apple" => "Apple Intelligence",
        "ollama" => "Ollama",
        "codex" => "Codex CLI",
        "claude" => "Claude Code",
        "openai" => "OpenAI",
        "anthropic" => "Anthropic",
        _ => "AI",
    }
    .to_owned()
}

pub(crate) fn default_provider(settings: &Settings) -> String {
    let on_mac = cfg!(target_os = "macos");
    let id = &settings.ask_provider;
    if providers().contains(id) && (id != "apple" || on_mac) {
        return id.clone();
    }
    if on_mac { "apple" } else { "ollama" }.to_owned()
}

pub(crate) fn ask_rows(s: &mut State) {
    s.rows.clear();
    s.selected = 0;
    if s.asking || !s.chat.is_empty() {
        s.detail = transcript(s);
        if s.asking {
            return;
        }
        let follow = !s.query.trim_ascii().is_empty();
        let paste = s.capabilities & PASTE_CAPABILITY != 0;
        let mut labels = Vec::new();
        if follow {
            labels.push("Send Follow-up");
        }
        if s.chat_paste == 2 && paste {
            labels.push("Paste to Active App");
        }
        labels.push("Copy Answer");
        if s.chat_paste == 1 && paste {
            labels.push("Paste to Active App");
        }
        labels.extend(["Copy Conversation", "Save as Note", "New Chat"]);
        let (id, title) = if follow {
            ("follow-up", "Ask Follow-up")
        } else {
            ("answer", "Answer")
        };
        s.rows.push(Row {
            id: id.to_owned(),
            title: title.to_owned(),
            actions: labels.into_iter().map(String::from).collect(),
            ..Row::default()
        });
        return;
    }
    s.detail.clear();
    let preferred = default_provider(&s.settings);
    for id in providers() {
        if id == "apple" && !cfg!(target_os = "macos") {
            continue;
        }
        let (group, subtitle, icon, action) = match id.as_str() {
            "apple" => ("Local", "On this Mac", "sparkles", "Ask Locally"),
            "ollama" => ("Local", "Local server", "chat-bot", "Ask Locally"),
            "codex" | "claude" => (
                "Command Line",
                "Uses your CLI sign-in",
                "terminal",
                "Send Question",
            ),
            _ => ("Cloud", "Requires your API key", "globe", "Send Question"),
        };
        if id == preferred {
            s.selected = s.rows.len() as u64;
        }
        s.rows.push(Row {
            title: provider_name(&id),
            id,
            subtitle: subtitle.to_owned(),
            group: group.to_owned(),
            icon: icon.to_owned(),
            actions: vec![action.to_owned()],
            ..Row::default()
        });
    }
}

pub(crate) fn finish_ask(s: &mut State, text: &str, error: &str) {
    s.asking = false;
    s.ask_direct = false;
    s.answer = text.to_owned();
    if text.is_empty() {
        toast(s, Tone::Failure, error);
        // give the question back so it can be sent again
        if s.query.is_empty() && !s.asked_title.contains('\n') {
            s.query = s.asked_title.clone();
        }
    } else {
        s.chat.push(Turn {
            title: s.asked_title.clone(),
            question: s.asked.clone(),
            answer: text.to_owned(),
            provider: s.chat_provider.clone(),
        });
        if s.chat.len() as u64 > chat_turns() {
            s.chat.remove(0);
        }
    }
    s.asked.clear();
    s.asked_title.clear();
    s.changed = true;
    if s.page == Page::Ask {
        refresh(s);
    }
}

/// Stops waiting for the current answer but keeps the conversation so far.
pub(crate) fn cancel_ask(s: &mut State) {
    if s.asking && !s.ask_direct {
        s.outbox.push(r#"{"op":"cancel-ask"}"#.to_owned());
    }
    // late results carry the old id and get dropped
    s.ask_id += 1;
    s.asking = false;
    s.ask_direct = false;
    if !s.asked_title.contains('\n') {
        s.query = s.asked_title.clone();
    }
    s.asked.clear();
    s.asked_title.clear();
    refresh(s);
}

/// Asks a provider, with the earlier turns of the conversation as context.
pub(crate) fn send_question(s: &mut State, provider: &str, title: &str, question: &str) {
    if question.trim_ascii().is_empty() {
        toast(s, Tone::Failure, "Type your question first");
        return;
    }
    if question.len() > 16000 {
        toast(s, Tone::Failure, "Shorten the question to 16 KB or less.");
        return;
    }
    if s.asking {
        toast(
            s,
            Tone::Info,
            "Wait for the answer, or press Esc to stop it",
        );
        return;
    }
    let prompt = chat_prompt(
        &s.chat,
        question,
        history_budget(provider),
        prompt_limit(provider),
    );
    let mut cli = None;
    if provider == "codex" || provider == "claude" {
        cli = cli_path(&s.home, provider);
        if cli.is_none() {
            let text = format!(
                "{} not found. Check your installation.",
                provider_name(provider)
            );
            toast(s, Tone::Failure, &text);
            return;
        }
        if fs::create_dir_all(path_in(&s.data, "ask")).is_err() {
            toast(s, Tone::Failure, "Couldn’t prepare the Ask AI folder.");
            return;
        }
    }
    s.chat_provider = provider.to_owned();
    s.chat_at = now_ns();
    s.asked = question.to_owned();
    s.asked_title = title.to_owned();
    s.query.clear();
    s.asking = true;
    s.ask_id += 1;
    s.ask_direct = cli.is_some() || provider == "apple";
    if let Some(path) = cli {
        let job = cli_job(s, provider, &path, &prompt, &system_env);
        request_job(s, job);
    } else if provider == "apple" {
        let job = Job {
            kind: "ask".to_owned(),
            argv: vec![helper_path("Assistant"), "ask".to_owned()],
            input: prompt.into_bytes(),
            seq: s.ask_id,
            seconds: 60,
            ..Job::default()
        };
        request_job(s, job);
    } else {
        s.outbox.push(format!(
            r#"{{"op":"ask","seq":{},"provider":{},"prompt":{}}}"#,
            s.ask_id,
            encode(provider),
            encode(&prompt)
        ));
    }
    ask_rows(s);
}

pub(crate) fn last_answer(s: &State) -> String {
    s.chat
        .last()
        .map(|turn| turn.answer.clone())
        .unwrap_or_default()
}

pub(crate) fn ask_action(s: &mut State, row: &Row, label: &str) {
    let question = s.query.trim_ascii().to_owned();
    if row.id != "answer" && row.id != "follow-up" {
        send_question(s, &row.id, &question, &question);
        return;
    }
    match label {
        "Send Follow-up" => {
            let provider = s.chat_provider.clone();
            send_question(s, &provider, &question, &question);
        }
        "Paste to Active App" => s.paste_pending = last_answer(s),
        "Copy Answer" => copy_and_hide(s, &last_answer(s)),
        "Copy Conversation" => copy_and_hide(s, &transcript(s)),
        "Save as Note" => {
            let note = chat_note(s);
            edit_note(s, "", &note);
        }
        _ => {
            clear_chat(s);
            navigate(s, Page::Ask);
        }
    }
}

fn copy_and_hide(s: &mut State, text: &str) {
    if native::copy(text.as_bytes()) == 1 {
        s.hide = s.hotkey;
    }
}

/// Runs a built-in AI command on the text selected in the app in front.
pub(crate) fn ai_command(s: &mut State, id: &str) {
    let Some(command) = find_ai_command(id) else {
        return;
    };
    let Some(text) = selected_text() else {
        missing_selection(s);
        return;
    };
    if text.len() > 12000 {
        toast(
            s,
            Tone::Failure,
            "Select less text, up to 12,000 characters.",
        );
        return;
    }
    // the selection is new context, so it starts its own chat
    clear_chat(s);
    navigate(s, Page::Ask);
    s.chat_paste = if command.replaces { 2 } else { 0 };
    let prompt = format!("{}\n\nText:\n\"\"\"\n{text}\n\"\"\"", command.instruction);
    let title = format!("{}\n{}", command.title, excerpt(&text, 280));
    let provider = default_provider(&s.settings);
    send_question(s, &provider, &title, &prompt);
}

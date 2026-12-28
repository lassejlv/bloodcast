use std::collections::HashSet;
use std::fs;

use crate::app::actions::{action_title, actions};
use crate::app::jobs::{Job, finish_job, lane, stale};
use crate::app::navigation::{back, navigate, refresh};
use crate::app::preferences::{ai_settings_flags, select_provider};
use crate::app::state::{Page, State};
use crate::extensions::protocol::receive;
use crate::features::ai::assistant::{
    ask_action, default_provider, finish_ask, provider_name, providers, send_question,
};
use crate::features::ai::chat::{
    Turn, ai_command_rows, ai_commands, chat_lifetime, chat_prompt, excerpt, expire_chat_at,
    find_ai_command,
};
use crate::features::ai::cli_assistant::{cli_job, cli_path};
use crate::features::ai::cli_models::{
    cli_model, codex_models_with, model_menu, select_effort, select_model,
};
use crate::features::intents::fallback_rows;
use crate::search::catalog::Settings;

fn no_env(_: &str) -> Option<String> {
    None
}

fn state(data: &str, home: &str) -> State {
    State {
        data: data.to_owned(),
        assets: ".".to_owned(),
        home: home.to_owned(),
        ..State::default()
    }
}

fn restored(settings: &Settings) -> Settings {
    let text = serde_json::to_string(settings).expect("settings encode");
    serde_json::from_str(&text).expect("settings decode")
}

fn has(list: &[String], wanted: &str) -> bool {
    list.iter().any(|item| item == wanted)
}

fn from_end(list: &[String], back: usize) -> &str {
    &list[list.len() - back]
}

#[test]
fn ask_ai_defaults_survive_restart_and_select_the_right_provider() {
    let old: Settings = serde_json::from_str(r#"{"history":false}"#).expect("old settings decode");
    let fallback = if cfg!(target_os = "macos") {
        "apple"
    } else {
        "ollama"
    };
    assert_eq!(default_provider(&old), fallback);
    let mut s = state("/data", "/home");
    let ids = providers();
    for (i, id) in ids.iter().enumerate().skip(1) {
        select_provider(&mut s, i as u64);
        assert!(s.save);
        let restored = restored(&s.settings);
        assert_eq!(&restored.ask_provider, id);
        navigate(&mut s, Page::Ask);
        assert_eq!(s.rows[s.selected as usize].id, restored.ask_provider);
        assert_eq!(
            fallback_rows("test", &restored)[0].title,
            format!("Ask {}", provider_name(&restored.ask_provider))
        );
    }
    select_provider(&mut s, 99);
    assert_eq!(s.settings.ask_provider, "anthropic");
    select_provider(&mut s, 2);
    assert_eq!((ai_settings_flags(&s) >> 9) & 7, 2);
    assert_eq!(cli_path(&s.home, "invalid"), None);
}

#[test]
fn cli_questions_use_stdin_a_separate_directory_and_limited_tool_access() {
    let env = |name: &str| (name == "BLOODCAST_CODEX_MODEL").then(|| "custom-model".to_owned());
    let mut s = state("/data", "/home");
    s.query = "--help; hello 'å'\nline two".to_owned();
    s.ask_id = 17;
    let codex = cli_job(&s, "codex", "/tools with spaces/codex", &s.query, &env);
    for wanted in [
        "/tools with spaces/codex",
        "exec",
        "read-only",
        "--ephemeral",
        "custom-model",
    ] {
        assert!(has(&codex.argv, wanted), "missing {wanted}");
    }
    assert_eq!(from_end(&codex.argv, 1), "-");
    let claude = cli_job(&s, "claude", "/tools/claude", &s.query, &env);
    for wanted in [
        "--print",
        "--safe-mode",
        "--no-session-persistence",
        "--tools",
        "",
    ] {
        assert!(has(&claude.argv, wanted), "missing {wanted:?}");
    }
    for job in [codex, claude] {
        assert_eq!((job.kind.as_str(), job.seq), ("ask", 17));
        assert_eq!(job.cwd, "/data/ask");
        assert!(!job.argv.iter().any(|arg| arg.contains("hello")));
        assert!(String::from_utf8_lossy(&job.input).ends_with(&s.query));
        assert_ne!(lane(&job.kind), lane("ocr"));
    }
}

#[test]
fn cli_answers_support_copy_and_save_and_discard_failed_or_cancelled_output() {
    let mut s = state(".", ".");
    s.page = Page::Ask;
    s.asking = true;
    s.ask_direct = true;
    s.ask_id = 4;
    let job = Job {
        kind: "ask".to_owned(),
        note: "claude".to_owned(),
        seq: 4,
        ..Job::default()
    };
    receive(
        &mut s,
        r#"{"topic":"answer","seq":4,"text":"wrong provider"}"#,
    );
    assert!(s.answer.is_empty() && s.asking);
    finish_job(&mut s, &job, 0, "Answer from CLI\n");
    assert_eq!(s.answer, "Answer from CLI");
    assert!(!s.asking && !s.ask_direct);
    assert!(has(&actions(&s), "Copy Answer") && has(&actions(&s), "Save as Note"));
    s.asking = true;
    s.ask_direct = true;
    finish_job(&mut s, &job, 1, "private diagnostic");
    assert!(s.answer.is_empty());
    assert!(s.notice.contains("Claude Code") && !s.notice.contains("private"));
    s.asking = true;
    s.ask_direct = true;
    back(&mut s);
    assert!(stale(&s, &job) && s.outbox.is_empty());
    finish_job(&mut s, &job, 0, "stale");
    assert!(s.answer.is_empty());
}

#[test]
fn the_cli_models_are_independent_persistent_and_override_environment_defaults() {
    let env = |name: &str| (name == "BLOODCAST_CODEX_MODEL").then(|| "environment-id".to_owned());
    let mut s = state("/data", "/home");
    s.query = "question".to_owned();
    s.settings =
        serde_json::from_str(r#"{"ask_provider":"claude"}"#).expect("partial settings decode");
    assert_eq!(cli_model(&s.settings, "codex", &env), "environment-id");
    let claude = cli_job(&s, "claude", "/bin/claude", "", &env);
    assert!(!has(&claude.argv, "--model"));
    select_model(&mut s, 42, "  test-codex  ");
    select_model(&mut s, 43, "custom/claude:1");
    assert!(s.save);
    assert_eq!(s.settings.ask_provider, "claude");
    s.settings = restored(&s.settings);
    let codex = cli_job(&s, "codex", "/bin/codex", "", &env);
    let claude = cli_job(&s, "claude", "/bin/claude", "", &env);
    assert_eq!(from_end(&codex.argv, 3), "--model");
    assert_eq!(from_end(&codex.argv, 2), "test-codex");
    assert_eq!(from_end(&claude.argv, 2), "--model");
    assert_eq!(from_end(&claude.argv, 1), "custom/claude:1");
    assert!(!has(&codex.argv, "environment-id") && !has(&claude.argv, "test-codex"));
    s.save = false;
    select_model(&mut s, 42, "--other-flag");
    select_model(&mut s, 43, "invalid\nname");
    assert!(!s.save);
    assert_eq!(s.settings.codex_model, "test-codex");
    assert_eq!(s.settings.claude_model, "custom/claude:1");
    select_model(&mut s, 42, "");
    assert_eq!(cli_model(&s.settings, "codex", &env), "environment-id");
    assert_eq!(cli_model(&s.settings, "claude", &env), "custom/claude:1");
    select_model(&mut s, 43, "Automatic");
    let claude = cli_job(&s, "claude", "/bin/claude", "", &env);
    assert!(!has(&claude.argv, "--model"));
}

#[test]
fn the_cli_effort_levels_are_independent_persistent_and_optional() {
    let mut s = state("/data", "/home");
    s.query = "question".to_owned();
    for provider in ["codex", "claude"] {
        let job = cli_job(&s, provider, "/bin/tool", "", &no_env);
        assert!(!has(&job.argv, "--effort"));
        assert_eq!(job.seconds, 120);
    }
    select_model(&mut s, 42, "test-codex");
    select_effort(&mut s, 44, 5);
    select_effort(&mut s, 45, 1);
    assert!(s.save);
    s.settings = restored(&s.settings);
    assert_eq!(s.settings.codex_effort, "max");
    assert_eq!(s.settings.claude_effort, "low");
    assert_eq!((ai_settings_flags(&s) >> 14) & 7, 5);
    assert_eq!((ai_settings_flags(&s) >> 17) & 7, 1);
    let codex = cli_job(&s, "codex", "/bin/codex", "", &no_env);
    let claude = cli_job(&s, "claude", "/bin/claude", "", &no_env);
    assert_eq!(from_end(&codex.argv, 3), "--effort");
    assert_eq!(from_end(&codex.argv, 2), "max");
    assert_eq!(from_end(&codex.argv, 1), "-");
    assert!(has(&codex.argv, "test-codex"));
    assert_eq!(codex.seconds, 600);
    assert_eq!(from_end(&claude.argv, 2), "--effort");
    assert_eq!(from_end(&claude.argv, 1), "low");
    assert_eq!(claude.seconds, 120);
    s.save = false;
    select_effort(&mut s, 44, 6);
    assert!(!s.save);
    assert_eq!(s.settings.codex_effort, "max");
    select_effort(&mut s, 44, 0);
    assert!(s.save);
    let codex = cli_job(&s, "codex", "/bin/codex", "", &no_env);
    assert!(!has(&codex.argv, "--effort"));
    s.settings.claude_effort = "--other-flag".to_owned();
    let claude = cli_job(&s, "claude", "/bin/claude", "", &no_env);
    assert!(!has(&claude.argv, "--effort"));
}

#[test]
fn model_menus_preserve_custom_choices_and_filter_the_local_codex_catalog() {
    let custom = std::env::temp_dir().join(format!("bloodcast-codex-{}", std::process::id()));
    fs::create_dir_all(&custom).expect("create the catalog folder");
    let path = custom.join("models_cache.json");
    let env = |name: &str| (name == "CODEX_HOME").then(|| custom.to_string_lossy().into_owned());
    let suggestions = codex_models_with("/home", &env);
    assert!(!suggestions.is_empty());
    fs::write(&path, "broken").expect("write a broken catalog");
    assert_eq!(codex_models_with("/home", &env), suggestions);
    fs::write(
        &path,
        r#"
{"unknown":true,"models":[{"slug":"shown","visibility":"list","extra":3},{"slug":"hidden","visibility":"hide"},{"slug":"shown","visibility":"list"},{"slug":"-oops","visibility":"list"},{"slug":"second","visibility":"list"}]}
"#,
    )
    .expect("write a catalog");
    let ids = codex_models_with("/home", &env);
    fs::remove_dir_all(&custom).expect("remove the catalog folder");
    assert_eq!(ids, ["shown", "second"]);
    assert_eq!(model_menu("custom", &ids), "custom\ncustom\nshown\nsecond");
    assert_eq!(model_menu("second", &ids), "second\nshown\nsecond");
    assert_eq!(model_menu("", &ids), "\nshown\nsecond");
}

#[test]
fn chat_memory_keeps_recent_turns_whole_shrinks_older_ones_and_stays_within_budget() {
    assert_eq!(chat_prompt(&[], "first", 6000, 16000), "first");
    let long = "word ".repeat(400);
    let chat: Vec<Turn> = (0..30)
        .map(|i| Turn {
            title: format!("q{i}"),
            question: format!("question {i}"),
            answer: format!("answer {i} {long}"),
            ..Turn::default()
        })
        .collect();
    let prompt = chat_prompt(&chat, "latest", 6000, 16000);
    assert!(prompt.ends_with("User: latest"));
    assert!(prompt.contains("question 29") && prompt.contains("question 28"));
    // the oldest turns fall outside the budget instead of growing the prompt
    assert!(!prompt.contains("question 0\n") && prompt.len() < 6400);
    // recent answers keep far more than older ones
    let recent = prompt.find("answer 29").unwrap_or(0);
    let older = prompt.find("answer 27").unwrap_or(0);
    assert!(recent > older && older > 0);
    assert_eq!(
        chat_prompt(&chat, "latest", 6000, 16000).len(),
        prompt.len()
    );
    // a question near the bridge limit leaves no room for history
    let huge = "abcde".repeat(3199);
    assert!(chat_prompt(&chat, &huge, 6000, 16000).len() <= 16000);
    assert_eq!(excerpt("  æøå æøå  ", 4), "æø…");
    assert_eq!(excerpt("short", 10), "short");
}

#[test]
fn follow_ups_go_to_the_same_provider_with_the_conversation_and_esc_peels_back_one_layer_at_a_time()
{
    let mut s = state("/", "/");
    s.page = Page::Ask;
    send_question(&mut s, "openai", "What is Rust?", "What is Rust?");
    assert!(s.asking && s.query.is_empty());
    assert_eq!(s.outbox.len(), 1);
    assert_eq!(s.chat_provider, "openai");
    assert!(s.detail.contains("What is Rust?") && s.detail.contains("Thinking…"));
    finish_ask(&mut s, "A language.", "");
    assert!(!s.asking);
    assert_eq!(s.chat.len(), 1);
    assert_eq!(s.chat[0].provider, "openai");
    assert_eq!(s.rows[0].id, "answer");
    assert!(has(&s.rows[0].actions, "New Chat") && !has(&s.rows[0].actions, "Send Follow-up"));
    s.query = "Who made it?".to_owned();
    refresh(&mut s);
    assert_eq!(s.rows[0].id, "follow-up");
    assert_eq!(s.rows[0].actions[0], "Send Follow-up");
    let row = s.rows[0].clone();
    ask_action(&mut s, &row, "Send Follow-up");
    assert!(s.asking);
    assert_eq!(s.outbox.len(), 2);
    for wanted in ["What is Rust?", "A language.", "Who made it?"] {
        assert!(s.outbox[1].contains(wanted), "missing {wanted}");
    }
    // typing while it answers doesn't throw the chat away
    s.query = "and".to_owned();
    back(&mut s);
    assert!(s.query.is_empty() && s.asking);
    back(&mut s);
    assert!(!s.asking);
    assert_eq!(s.query, "Who made it?");
    assert_eq!(s.chat.len(), 1);
    s.query.clear();
    back(&mut s);
    assert!(s.page != Page::Ask);
    assert_eq!(s.chat.len(), 1);
    // coming back to Ask AI picks the conversation up again
    navigate(&mut s, Page::Ask);
    assert!(s.detail.contains("A language."));
}

#[test]
fn stale_chats_expire_and_ai_commands_are_listed() {
    let mut s = state(".", ".");
    s.chat.push(Turn {
        title: "q".to_owned(),
        question: "q".to_owned(),
        answer: "a".to_owned(),
        ..Turn::default()
    });
    s.chat_at = 1;
    expire_chat_at(&mut s, 1 + chat_lifetime());
    assert_eq!(s.chat.len(), 1);
    expire_chat_at(&mut s, 2 + chat_lifetime());
    assert!(s.chat.is_empty());
    let mut ids = HashSet::new();
    for command in ai_commands() {
        assert!(command.id.starts_with("ai:"));
        assert!(ids.insert(command.id));
    }
    assert_eq!(ai_command_rows().len(), ai_commands().len());
    let fix = find_ai_command("ai:fix").expect("the fix command exists");
    assert!(fix.replaces);
    assert_eq!(action_title(&ai_command_rows()[0]), "Run on Selection");
}

//! The native window, input and system code in `native/`.
//!
//! Everything here belongs to the thread that called [`open`]. Calls take turns, so a second
//! thread can't corrupt the native state, but AppKit still refuses to draw from one.

use std::sync::{Mutex, PoisonError};

static TURN: Mutex<()> = Mutex::new(());

mod ffi {
    unsafe extern "C" {
        pub(super) fn bc_open() -> u32;
        pub(super) fn bc_bind(slot: u32, mods: u32, key: u32) -> u32;
        #[cfg(target_os = "macos")]
        pub(super) fn bc_launch_key(spotlight: u32) -> u32;
        #[cfg(target_os = "macos")]
        pub(super) fn bc_menu_bar(on: u32);
        #[cfg(target_os = "macos")]
        pub(super) fn bc_recording(on: u32);
        #[cfg(target_os = "macos")]
        pub(super) fn bc_emoji_settings(
            tone: u32,
            frequent: u32,
            hotkey: *const u8,
            hotkey_len: usize,
            note: *const u8,
            note_len: usize,
            failed: u32,
        );
        #[cfg(target_os = "macos")]
        pub(super) fn bc_access() -> u32;
        #[cfg(target_os = "macos")]
        pub(super) fn bc_ask_access();
        #[cfg(target_os = "macos")]
        pub(super) fn bc_ask_automation();
        pub(super) fn bc_window(action: u32) -> u32;
        pub(super) fn bc_targets(data: *mut u8, data_len: usize) -> u32;
        pub(super) fn bc_focus(index: u32) -> u32;
        pub(super) fn bc_show(visible: u32);
        pub(super) fn bc_compact(on: u32);
        pub(super) fn bc_toast(
            tone: u32,
            text: *const u8,
            text_len: usize,
            buttons: *const u8,
            buttons_len: usize,
            serial: u32,
        );
        pub(super) fn bc_settings(
            light: u32,
            glass: u32,
            history: u32,
            flags: u32,
            codex: *const u8,
            codex_len: usize,
            claude: *const u8,
            claude_len: usize,
        );
        pub(super) fn bc_editor(content: *const u8, content_len: usize, fresh: u32);
        pub(super) fn bc_confirm(
            title: *const u8,
            title_len: usize,
            message: *const u8,
            message_len: usize,
            verb: *const u8,
            verb_len: usize,
            cancel: *const u8,
            cancel_len: usize,
            icon: *const u8,
            icon_len: usize,
            flags: u32,
        ) -> u32;
        pub(super) fn bc_welcome(
            flags: u32,
            light: u32,
            history: u32,
            logo: *const u8,
            logo_len: usize,
        );
        pub(super) fn bc_layout(
            mode: u32,
            title: *const u8,
            title_len: usize,
            preview: *const u8,
            preview_len: usize,
            info: *const u8,
            info_len: usize,
        );
        pub(super) fn bc_update() -> u32;
        pub(super) fn bc_lock() -> u32;
        pub(super) fn bc_quit(path: *const u8, path_len: usize) -> u32;
        pub(super) fn bc_snippets(on: u32, keys: *const u8, keys_len: usize);
        pub(super) fn bc_expand(text: *const u8, text_len: usize) -> u32;
        pub(super) fn bc_grid(data: *const u8, data_len: usize);
        pub(super) fn bc_emoji_version() -> u32;
        pub(super) fn bc_related(
            word: *const u8,
            word_len: usize,
            data: *mut u8,
            data_len: usize,
        ) -> u32;
        pub(super) fn bc_zone(name: *const u8, name_len: usize, time: i64) -> u32;
        pub(super) fn bc_zone_short(
            name: *const u8,
            name_len: usize,
            time: i64,
            data: *mut u8,
            data_len: usize,
        ) -> u32;
        pub(super) fn bc_card(
            index: u32,
            left: *const u8,
            left_len: usize,
            left_note: *const u8,
            left_note_len: usize,
            right: *const u8,
            right_len: usize,
            right_note: *const u8,
            right_note_len: usize,
        );
        pub(super) fn bc_sign_in(
            url: *const u8,
            url_len: usize,
            scheme: *const u8,
            scheme_len: usize,
        );
        pub(super) fn bc_close();
        pub(super) fn bc_begin(
            light: u32,
            glass: u32,
            depth: u32,
            query: *const u8,
            query_len: usize,
            placeholder: *const u8,
            placeholder_len: usize,
            filter: *const u8,
            filter_len: usize,
        );
        pub(super) fn bc_view(data: *const u8, data_len: usize);
        pub(super) fn bc_detail(data: *const u8, data_len: usize);
        pub(super) fn bc_row(
            index: u32,
            group: *const u8,
            group_len: usize,
            title: *const u8,
            title_len: usize,
            subtitle: *const u8,
            subtitle_len: usize,
            meta: *const u8,
            meta_len: usize,
            icon: *const u8,
            icon_len: usize,
            color: u32,
        );
        pub(super) fn bc_accessory(index: u32, avatar: *const u8, avatar_len: usize);
        pub(super) fn bc_select(
            selected: u32,
            status: *const u8,
            status_len: usize,
            action: *const u8,
            action_len: usize,
        );
        pub(super) fn bc_end(
            selected: u32,
            status: *const u8,
            status_len: usize,
            action: *const u8,
            action_len: usize,
            detail: *const u8,
            detail_len: usize,
            loading: u32,
        );
        pub(super) fn bc_action(index: u32, label: *const u8, label_len: usize, filter: u32);
        pub(super) fn bc_menu(filter: u32);
        pub(super) fn bc_poll(wait_ms: u32, text: *mut u8, text_len: usize) -> u32;
        pub(super) fn bc_masked(on: u32);
        pub(super) fn bc_bar(id: *const u8, id_len: usize, view: *const u8, view_len: usize);
        pub(super) fn bc_bar_host(argv: *const u8, argv_len: usize, light: u32);
        pub(super) fn bc_selection(text: *mut u8, text_len: usize) -> u32;
        pub(super) fn bc_extensions(data: *const u8, data_len: usize);
        pub(super) fn bc_front();
        pub(super) fn bc_copy(text: *const u8, text_len: usize) -> u32;
        pub(super) fn bc_paste(kind: u32, data: *const u8, data_len: usize) -> u32;
        pub(super) fn bc_clipboard(text: *mut u8, text_len: usize) -> u32;
        pub(super) fn bc_copied() -> u32;
        pub(super) fn bc_tidy();
        pub(super) fn bc_rich(data: *mut u8, data_len: usize) -> u32;
        pub(super) fn bc_copy_rich(kind: u32, data: *const u8, data_len: usize) -> u32;
        pub(super) fn bc_copy_concealed(kind: u32, data: *const u8, data_len: usize) -> u32;
        pub(super) fn bc_frontmost(data: *mut u8, data_len: usize) -> u32;
        pub(super) fn bc_thumbnail(data: *const u8, data_len: usize);
        pub(super) fn bc_helper(
            name: *const u8,
            name_len: usize,
            input: *const u8,
            input_len: usize,
            output: *mut u8,
            output_len: usize,
        ) -> u32;
    }
}

/// Calls one native function while no other thread is in native code.
macro_rules! native {
    ($name:ident($($argument:expr),* $(,)?)) => {{
        let _turn = TURN.lock().unwrap_or_else(PoisonError::into_inner);
        // SAFETY: the declaration matches the C signature, and the wrappers below pass each
        // pointer with the length of the live slice it came from. Native code reads or writes only
        // within that length, copies what it keeps, and doesn't call back into Rust.
        unsafe { ffi::$name($($argument),*) }
    }};
}

pub(crate) fn open() -> u32 {
    native!(bc_open())
}

pub(crate) fn bind(slot: u32, mods: u32, key: u32) -> u32 {
    native!(bc_bind(slot, mods, key))
}

/// register the shortcut that opens the launcher
///
/// @param spotlight take `⌘ Space` from Spotlight when set
///
/// @returns capability bits for the shortcut it got
#[cfg(target_os = "macos")]
pub(crate) fn launch_key(spotlight: u32) -> u32 {
    native!(bc_launch_key(spotlight))
}

/// show or hide cuebar's item in the menu bar
///
/// @param on show the item when set
#[cfg(target_os = "macos")]
pub(crate) fn menu_bar(on: u32) {
    native!(bc_menu_bar(on));
}

/// let the search field take pressed shortcuts instead of only typed ones
///
/// @param on record when set
#[cfg(target_os = "macos")]
pub(crate) fn recording(on: u32) {
    native!(bc_recording(on));
}

/// give the emoji page in settings its values
///
/// @param tone skin tone index
/// @param frequent how many frequently used emoji are remembered
/// @param hotkey shortcut that opens the picker, or empty
/// @param note about the last change, or empty
/// @param failed 1 when the note says why the change didn't apply
#[cfg(target_os = "macos")]
pub(crate) fn emoji_settings(tone: u32, frequent: u32, hotkey: &[u8], note: &[u8], failed: u32) {
    native!(bc_emoji_settings(
        tone,
        frequent,
        hotkey.as_ptr(),
        hotkey.len(),
        note.as_ptr(),
        note.len(),
        failed,
    ));
}

/// whether macOS lets Cuebar control other apps right now, without a restart after a change
#[cfg(target_os = "macos")]
pub(crate) fn access() -> bool {
    native!(bc_access()) == 1
}

/// Other systems don't ask for it.
#[cfg(not(target_os = "macos"))]
pub(crate) fn access() -> bool {
    true
}

/// open the accessibility page in system settings with the guide next to it
#[cfg(target_os = "macos")]
pub(crate) fn ask_access() {
    native!(bc_ask_access());
}

/// open the automation page in system settings with the guide next to it
#[cfg(target_os = "macos")]
pub(crate) fn ask_automation() {
    native!(bc_ask_automation());
}

pub(crate) fn window(action: u32) -> u32 {
    native!(bc_window(action))
}

pub(crate) fn targets(data: &mut [u8]) -> u32 {
    native!(bc_targets(data.as_mut_ptr(), data.len()))
}

pub(crate) fn focus(index: u32) -> u32 {
    native!(bc_focus(index))
}

pub(crate) fn show(visible: u32) {
    native!(bc_show(visible));
}

pub(crate) fn compact(on: u32) {
    native!(bc_compact(on));
}

/// Shows a toast, or takes it away when there's no text. `buttons` has up to two titles, one per
/// line. Event 61 reports a click on one of them as `serial << 2 | index`, and the end of a toast with
/// buttons as `serial << 2 | 3`.
pub(crate) fn toast(tone: u32, text: &[u8], buttons: &[u8], serial: u32) {
    native!(bc_toast(
        tone,
        text.as_ptr(),
        text.len(),
        buttons.as_ptr(),
        buttons.len(),
        serial,
    ));
}

pub(crate) fn settings(
    light: u32,
    glass: u32,
    history: u32,
    flags: u32,
    codex: &[u8],
    claude: &[u8],
) {
    native!(bc_settings(
        light,
        glass,
        history,
        flags,
        codex.as_ptr(),
        codex.len(),
        claude.as_ptr(),
        claude.len(),
    ));
}

pub(crate) fn editor(content: &[u8], fresh: u32) {
    native!(bc_editor(content.as_ptr(), content.len(), fresh));
}

pub(crate) fn confirm(title: &[u8], message: &[u8], verb: &[u8], destructive: u32) -> u32 {
    ask(title, message, verb, b"Cancel", b"", destructive)
}

/// Asks with a picture and two buttons of its own. Bit 0 of `flags` is for something destructive, and
/// bit 1 offers not to ask again. The answer has bit 0 for yes, and bit 1 for not asking again.
///
/// The picture is JSON, and on Linux the path of a file.
pub(crate) fn ask(
    title: &[u8],
    message: &[u8],
    verb: &[u8],
    cancel: &[u8],
    icon: &[u8],
    flags: u32,
) -> u32 {
    native!(bc_confirm(
        title.as_ptr(),
        title.len(),
        message.as_ptr(),
        message.len(),
        verb.as_ptr(),
        verb.len(),
        cancel.as_ptr(),
        cancel.len(),
        icon.as_ptr(),
        icon.len(),
        flags,
    ))
}

pub(crate) fn welcome(flags: u32, light: u32, history: u32, logo: &[u8]) {
    native!(bc_welcome(flags, light, history, logo.as_ptr(), logo.len()));
}

pub(crate) fn layout(mode: u32, title: &[u8], preview: &[u8], info: &[u8]) {
    native!(bc_layout(
        mode,
        title.as_ptr(),
        title.len(),
        preview.as_ptr(),
        preview.len(),
        info.as_ptr(),
        info.len(),
    ));
}

pub(crate) fn update() -> u32 {
    native!(bc_update())
}

pub(crate) fn lock() -> u32 {
    native!(bc_lock())
}

/// Asks every running copy of the app at `path` to quit and returns how many were asked.
pub(crate) fn quit(path: &[u8]) -> u32 {
    native!(bc_quit(path.as_ptr(), path.len()))
}

/// Watches typing in other apps for these keywords, one id and keyword per line split by a tab.
pub(crate) fn snippets(on: u32, keys: &[u8]) {
    native!(bc_snippets(on, keys.as_ptr(), keys.len()));
}

/// Pastes into the app being typed in and restores the clipboard. Returns 1 when sent.
pub(crate) fn expand(text: &[u8]) -> u32 {
    native!(bc_expand(text.as_ptr(), text.len()))
}

pub(crate) fn grid(data: &[u8]) {
    native!(bc_grid(data.as_ptr(), data.len()));
}

pub(crate) fn emoji_version() -> u32 {
    native!(bc_emoji_version())
}

pub(crate) fn related(word: &[u8], data: &mut [u8]) -> u32 {
    native!(bc_related(
        word.as_ptr(),
        word.len(),
        data.as_mut_ptr(),
        data.len()
    ))
}

pub(crate) fn zone(name: &[u8], time: i64) -> u32 {
    native!(bc_zone(name.as_ptr(), name.len(), time))
}

pub(crate) fn zone_short(name: &[u8], time: i64, data: &mut [u8]) -> u32 {
    native!(bc_zone_short(
        name.as_ptr(),
        name.len(),
        time,
        data.as_mut_ptr(),
        data.len(),
    ))
}

pub(crate) fn card(index: u32, left: &[u8], left_note: &[u8], right: &[u8], right_note: &[u8]) {
    native!(bc_card(
        index,
        left.as_ptr(),
        left.len(),
        left_note.as_ptr(),
        left_note.len(),
        right.as_ptr(),
        right.len(),
        right_note.as_ptr(),
        right_note.len(),
    ));
}

pub(crate) fn sign_in(url: &[u8], scheme: &[u8]) {
    native!(bc_sign_in(
        url.as_ptr(),
        url.len(),
        scheme.as_ptr(),
        scheme.len()
    ));
}

pub(crate) fn close() {
    native!(bc_close());
}

pub(crate) fn begin(
    light: u32,
    glass: u32,
    depth: u32,
    query: &[u8],
    placeholder: &[u8],
    filter: &[u8],
) {
    native!(bc_begin(
        light,
        glass,
        depth,
        query.as_ptr(),
        query.len(),
        placeholder.as_ptr(),
        placeholder.len(),
        filter.as_ptr(),
        filter.len(),
    ));
}

pub(crate) fn view(data: &[u8]) {
    native!(bc_view(data.as_ptr(), data.len()));
}

pub(crate) fn detail(data: &[u8]) {
    native!(bc_detail(data.as_ptr(), data.len()));
}

pub(crate) fn row(
    index: u32,
    group: &[u8],
    title: &[u8],
    subtitle: &[u8],
    meta: &[u8],
    icon: &[u8],
    color: u32,
) {
    native!(bc_row(
        index,
        group.as_ptr(),
        group.len(),
        title.as_ptr(),
        title.len(),
        subtitle.as_ptr(),
        subtitle.len(),
        meta.as_ptr(),
        meta.len(),
        icon.as_ptr(),
        icon.len(),
        color,
    ));
}

pub(crate) fn accessory(index: u32, avatar: &[u8]) {
    native!(bc_accessory(index, avatar.as_ptr(), avatar.len()));
}

pub(crate) fn select(selected: u32, status: &[u8], action: &[u8]) {
    native!(bc_select(
        selected,
        status.as_ptr(),
        status.len(),
        action.as_ptr(),
        action.len(),
    ));
}

pub(crate) fn end(selected: u32, status: &[u8], action: &[u8], detail: &[u8], loading: u32) {
    native!(bc_end(
        selected,
        status.as_ptr(),
        status.len(),
        action.as_ptr(),
        action.len(),
        detail.as_ptr(),
        detail.len(),
        loading,
    ));
}

pub(crate) fn action(index: u32, label: &[u8], filter: u32) {
    native!(bc_action(index, label.as_ptr(), label.len(), filter));
}

pub(crate) fn menu(filter: u32) {
    native!(bc_menu(filter));
}

/// Waits for input. The event is in the low byte and the length of its text above that.
pub(crate) fn poll(wait_ms: u32, text: &mut [u8]) -> u32 {
    native!(bc_poll(wait_ms, text.as_mut_ptr(), text.len()))
}

/// Hides what is typed in the search field.
pub(crate) fn masked(on: u32) {
    native!(bc_masked(on));
}

pub(crate) fn bar(id: &[u8], view: &[u8]) {
    native!(bc_bar(id.as_ptr(), id.len(), view.as_ptr(), view.len()));
}

/// The command that keeps an open menu up to date. The app can't do it, because menus block its loop.
pub(crate) fn bar_host(argv: &[u8], light: u32) {
    native!(bc_bar_host(argv.as_ptr(), argv.len(), light));
}

/// The text selected in the app behind the launcher, as its length.
pub(crate) fn selection(text: &mut [u8]) -> u32 {
    native!(bc_selection(text.as_mut_ptr(), text.len()))
}

/// Installed extensions as JSON, for the settings window.
pub(crate) fn extensions(data: &[u8]) {
    native!(bc_extensions(data.as_ptr(), data.len()));
}

/// Brings the open settings, editor or welcome window forward.
pub(crate) fn front() {
    native!(bc_front());
}

pub(crate) fn copy(text: &[u8]) -> u32 {
    native!(bc_copy(text.as_ptr(), text.len()))
}

/// Kind 0 is text. Other kinds match [`copy_rich`]. Returns 1 when sent and 2 when macOS
/// doesn't let Cuebar paste.
pub(crate) fn paste(kind: u32, data: &[u8]) -> u32 {
    native!(bc_paste(kind, data.as_ptr(), data.len()))
}

pub(crate) fn clipboard(text: &mut [u8]) -> u32 {
    native!(bc_clipboard(text.as_mut_ptr(), text.len()))
}

/// 0 unchanged, 1 inspect rich formats, 2 text only.
pub(crate) fn copied() -> u32 {
    native!(bc_copied())
}

pub(crate) fn tidy() {
    native!(bc_tidy());
}

pub(crate) fn rich(data: &mut [u8]) -> u32 {
    native!(bc_rich(data.as_mut_ptr(), data.len()))
}

pub(crate) fn copy_rich(kind: u32, data: &[u8]) -> u32 {
    native!(bc_copy_rich(kind, data.as_ptr(), data.len()))
}

/// Copies text (kind 0) or files (kind 4) with the marks that keep them out of clipboard histories,
/// ours and those of other apps.
pub(crate) fn copy_concealed(kind: u32, data: &[u8]) -> u32 {
    native!(bc_copy_concealed(kind, data.as_ptr(), data.len()))
}

/// The app behind the launcher as its name, path, bundle identifier and window, one per line.
/// Returns the length, which is 0 when there is none.
pub(crate) fn frontmost(data: &mut [u8]) -> u32 {
    native!(bc_frontmost(data.as_mut_ptr(), data.len()))
}

pub(crate) fn thumbnail(data: &[u8]) {
    native!(bc_thumbnail(data.as_ptr(), data.len()));
}

/// Work for a process of its own. The low byte is 0 when it's done, 1 when it failed and 2 when it
/// isn't possible here.
pub(crate) fn helper(name: &[u8], input: &[u8], output: &mut [u8]) -> u32 {
    native!(bc_helper(
        name.as_ptr(),
        name.len(),
        input.as_ptr(),
        input.len(),
        output.as_mut_ptr(),
        output.len(),
    ))
}

/// macOS and Windows draw the emoji grid and menu bar items themselves, and have a key for Ask AI.
/// Linux lists emoji as plain rows.
pub(crate) fn draws_pages() -> bool {
    !cfg!(target_os = "linux")
}

pub(crate) fn on_windows() -> bool {
    cfg!(windows)
}

/// Explorer only understands backslashes, and [`path_in`] joins with slashes.
pub(crate) fn system_path(path: &str) -> String {
    if on_windows() {
        path.replace('/', "\\")
    } else {
        path.to_owned()
    }
}

/// Joins with a slash on every system. An absolute `name` replaces `dir`.
pub(crate) fn path_in(dir: &str, name: &str) -> String {
    if name.is_empty() {
        dir.to_owned()
    } else if dir.is_empty() || name.starts_with('/') {
        name.to_owned()
    } else if dir.ends_with('/') {
        format!("{dir}{name}")
    } else {
        format!("{dir}/{name}")
    }
}

pub(crate) fn flag(value: bool) -> u32 {
    u32::from(value)
}

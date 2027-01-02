# Using Cuebar

Shortcuts below are for macOS. Use Ctrl instead of ⌘ on Linux and Windows.

## The basics

| Key | What it does |
| --- | --- |
| `⌥ Space` | Open or hide Cuebar (`Alt Space` on Linux and Windows) |
| `↑` `↓` `Return` | Pick a result and run it |
| `Tab` | Ask AI from the home page on a Mac or Windows, or change the filter elsewhere |
| `⌘P` | Change the filter |
| `⌘K` | Show actions for the selected result. Type to search them, or press `⌘1` to `⌘9` to run one |
| `⌘,` | Open settings |
| `Esc` | Clear the search, go back, then hide |

Cuebar reopens where you left it. After 90 seconds, or once you've run something, it starts with an empty search again.

If the shortcut is taken, Cuebar tries `Ctrl Alt Space`. Most Wayland desktops reserve both, so bind the executable in your desktop's shortcut settings instead. It then runs once each time you press it.

On a Mac, turn on **Replace Spotlight** in **Settings → General** to open Cuebar with `⌘ Space`. Cuebar turns Spotlight's shortcut off for you and gives it back when you turn the option off or quit. If another app already uses `⌘ Space`, Cuebar keeps its usual shortcut.

On a Mac, the key in the menu bar opens Cuebar or its settings, checks for updates and quits it. Hide it with **Show in menu bar** in **Settings → General**.

**Settings → General** on a Mac also lets you open Cuebar at login, grant Accessibility access, choose whether updates check and install automatically, and quit Cuebar.

For a smaller launcher, turn on **Compact mode** in **Settings → Appearance** (it's directly in Settings on Linux and Windows). It shows only the search bar until you type or press `↓`.

Messages from Cuebar and its extensions appear in a small toast below the launcher, or at the bottom of the screen when the launcher is hidden.

Search for “Welcome to Cuebar” to see the first-run window again, or “Quit Cuebar” to stop it.

## Applications

Cuebar checks for installed, renamed and removed applications in the background every minute, even while the launcher is hidden. On macOS and Windows, changes in the Applications folders or Start menu also trigger an earlier check. Run **Refresh Applications and Extensions** to refresh both lists immediately.

On macOS, `⌘K` → **Uninstall Application…** quits an app and moves it to the Trash, so Finder's **Put Back** still works. It's offered for apps in `/Applications` and `~/Applications`, not for system apps. Apps installed by an administrator ask for your password. Settings and data in `~/Library` stay where they are.

On Windows, the same action opens the app's own uninstaller, or removes a Store app and its data. It's offered for apps Windows can remove.

## Aliases and hotkeys

Select an app or command, press `⌘K` and choose **Set Alias** or **Set Hotkey**. Type something like `gh` or `Ctrl+Alt+G` and press Return. Submit an empty value to remove it. **Manage Hotkeys and Aliases** shows them all.

On a Mac you can also press a shortcut that has Ctrl or Option in it, and use punctuation such as `Ctrl+.`. Use the character the key types without Shift on your keyboard. `Space` works as a key on every system, for example `Ctrl+Cmd+Space`.

## Pasting on a Mac

Pasting emoji, snippets and clipboard entries into other apps needs Accessibility access. Without it, Cuebar copies instead and offers to set it up. It opens the right page in System Settings with a small window next to it: drag the Cuebar icon from there into the list. If you can't drag, click the icon and turn on Cuebar in the list. From macOS 27.3, click **+** in System Settings and choose Cuebar instead, then **Override System Protections**.

If Cuebar is already on there but still can't paste, the permission belongs to an older build. Select it, click **−** and add it again. **Settings → General → Permissions** shows what's allowed.

Cuebar counts launches locally to rank results. It doesn't save your searches.

## Files

**Search Files** starts in your home folder. Two characters or more also search subfolders. Return opens a file or enters a folder, and `⌘K` can reveal it or copy its path.

It uses Spotlight from your home folder on macOS and scans file names everywhere else. It searches names, not contents, and skips hidden folders, symlinks and things like `node_modules`. You get at most 200 items from the current folder and 100 from subfolders, so a broad search can be incomplete. No index is saved.

## Windows

**Window Management** moves the app you were just using: halves, thirds, quarters, center, maximize, restore or another display. **Switch Windows** and **Switch Applications** jump to something already open.

On macOS, repeat **Left Half**, **Right Half** or **Center Half** on the same window to cycle through half, one third and two thirds. Center Half varies the height on portrait displays. **Center** keeps the window's size. Changing the command, moving the window or resizing it manually starts a new cycle.

In **Set Hotkey**, arrow names work with modifiers, for example `Ctrl+Shift+Cmd+Left`.

macOS needs Accessibility access to move apps or pick individual windows. Linux needs X11 and an EWMH window manager. Wayland doesn't allow either.

## Snippets and Quicklinks

Run **Create Snippet** or **Create Quicklink**. Fill in the name and keyword lines, then the template. The keyword can be blank:

```text
Name: Search GitHub
Keyword: gh
https://github.com/search?q={query}
```

Snippets can use `{argument}`, `{date}`, `{time}` and `{clipboard}`. Quicklinks can't read the clipboard. Type the keyword in Cuebar to use one, or give it a hotkey.

On a Mac, typing a snippet's keyword in any app replaces it with the snippet right away, as long as the keyword starts a word. `addr` expands after a space or at the start of a line, but not inside `maddr`. Keywords that start with a symbol, like `;addr`, expand anywhere. Snippets with `{argument}` open Cuebar to ask for it, then paste into the app you were typing in. Your clipboard is put back afterwards, and the snippet stays out of clipboard history.

This needs Accessibility access and doesn't work in password fields. Turn it off with **Expand snippets** in **Settings → General**. If one keyword starts another, like `addr` and `address`, the shorter one always wins, so give them distinct keywords. Linux and Windows don't expand snippets in other apps yet.

Templates are saved as plain text, so keep secrets out of them.

## Exchange rates

Currencies use the daily [ECB reference rates](https://www.ecb.europa.eu/stats/eurofxref/eurofxref-daily.xml), and the result shows their date. Run **Refresh Exchange Rates** to update them.

## Questions and sentences

Type it the way you'd say it. The answer shows up as a card, Return copies it, and `⌘Return` puts it back in the search so you can keep going.

- **Money and units:** `what is $12 to dkk`, `how many cups in a liter`, `6'2" to m`, `100 kr med moms`
- **Math:** `split a 480 kr dinner between 4 people with 10 percent tip`, `20 is what percent of 80`, `$1000 at 5% for 10 years`
- **Time:** `5pm ldn in sf`, `time diff tokyo`, `monday in 3 weeks`, `days until christmas`, `week 44 2026`
- **Commands:** `turn off my mac`, `make it dark`, `put this window on the left`, `open my downloads`, `where is my tax report`

On a Mac with Apple Intelligence, sentences Cuebar can't read are rewritten by Apple's on-device model. That takes about a second. The card shows how it was read, and Cuebar still does the math itself. The model can't suggest shutting down, sleeping or anything else that would interrupt you.

On Mac, `Tab` asks your default Ask AI provider. Apple Intelligence is the default until you choose another provider in Settings. There's no weather, stocks or flight tracking.

## Emoji and symbols

**Search Emoji & Symbols** pastes the one you pick into the app you were using. `Tab` changes the category, and `⌘K` can copy instead or set your skin tone.

On a Mac, **Settings → Emoji** sets a shortcut that opens the picker from any app: click the shortcut field and press the keys, like `⌃⌘Space`. `Delete` removes it and `Esc` cancels. The same page sets your skin tone and clears frequently used emoji.

You don't need the exact name. `so tired`, `lgtm`, `:)`, `:thumbsup:` and typos like `rokcet` all work, along with some Danish words. The emoji you use most move up. It all runs on your computer. On a Mac, words Cuebar doesn't know are matched with Apple's built-in word model.

## System commands

Search for **Shut Down**, **Restart**, **Sleep**, **Lock Screen**, **Empty Trash**, **Toggle Mute** and more. On Windows the trash commands say **Recycle Bin**. You only see what your system supports. Shutting down, restarting, logging out and emptying the trash ask first.

## Notes

`⌘N` creates a note and `⌘S` saves it. The first line is the title. **Create Daily Note** makes one for today, **Search Notes** searches titles and text, and `⌘.` pins a note.

Notes are Markdown files in `~/.cuebar/notes`. They aren't synced or encrypted.

## Clipboard history

This is off until you turn it on, because it can pick up sensitive things. It keeps 50 recent items and 50 pins in memory: text up to 32 KiB, plus images and file references up to 4 MiB each.

`⌘.` pins an item, `⌘Return` copies text, and `⌘K` → **Recognize Text** reads text from an image locally. Pasting straight into another app needs permission on macOS and `xdotool` on X11. Some apps block it.

**Encrypted Clipboard History** is a separate command that keeps history across restarts. The key lives in your system keyring, and Linux needs a running Secret Service. Without a keyring nothing is saved. Turning clipboard history off clears it and asks to delete the saved copy. More in [clipboard storage](../bridge/CLIPBOARD.md).

## Ask AI

Open **Cuebar Settings → Ask AI** to choose a default. On Mac and Windows, type a question on the home screen and press `Tab` to use it. Open **Ask AI** to choose a different provider for one question. Press `Esc` to cancel.

- **Apple Intelligence** runs on your Mac, if it supports it and has it turned on.
- **Ollama** runs locally on `127.0.0.1:11434`. It uses `llama3.2` unless you set `CUEBAR_OLLAMA_MODEL`. You need to download the model yourself.
- **Codex CLI** and **Claude Code** use the command line tools installed on your computer. Sign in from Terminal with `codex login` or `claude auth login`. Cuebar runs a new noninteractive session for each question. You don’t need a separate Cuebar API key.
- **OpenAI** and **Anthropic** need `CUEBAR_OPENAI_KEY` or `CUEBAR_ANTHROPIC_KEY`. Change the model with `CUEBAR_OPENAI_MODEL` or `CUEBAR_ANTHROPIC_MODEL`.

### Follow-up questions

After an answer, type a follow-up and press Return to keep the conversation going with the same provider. `⌘K` can copy the answer or the whole conversation, save it as a note, or start a **New Chat**. `Esc` clears what you typed, then stops an answer that's still coming, then goes back.

The conversation stays when you close Cuebar or leave Ask AI, so `Tab` on the home screen carries on where you left off. It starts over after 30 minutes without a new question. Conversations live in memory only and are never saved unless you choose **Save as Note**.

To keep costs steady, each follow-up sends a short version of the conversation instead of all of it. The last two exchanges go in nearly whole, older ones are shortened, and the oldest drop out. A long conversation uses about as many tokens per question as a short one, but the provider may forget details from much earlier.

### AI Commands

Select text in any app, open Cuebar and run **Fix Spelling and Grammar**, **Improve Writing**, **Change Tone to Professional**, **Change Tone to Friendly**, **Make Shorter**, **Summarize**, **Explain This in Simple Terms** or **Find Bugs in Code**. They use your default provider and open as a new conversation, so you can ask follow-ups. For the ones that rewrite text, Return pastes the result over your selection. Give a command a hotkey to run it without opening Cuebar. Reading the selection needs Accessibility access on a Mac. They read only what you selected, never your clipboard.

To make your own, run **Create AI Command**. Like a snippet, it has a name and keyword line, then the prompt:

```text
Name: Translate to Danish
Keyword: dk
Translate this to Danish and reply with only the translation:
{selection}
```

`{selection}` is the text you've selected. A prompt without it works as a saved question, like `Give me a dinner idea with {argument}`. `{argument}` asks for input first, and `{date}` and `{time}` work too. Your commands appear in search with the built-in ones, can have aliases and hotkeys, and `⌘K` can edit or delete them. When a command used your selection, `⌘K` → **Paste to Active App** puts the answer back. They're saved as plain text in `~/.cuebar/ai-commands.json`, so keep secrets out of them.

### Privacy and limits

The CLIs run locally and may send your question to a remote model. Cuebar sends it as soon as you ask, without a confirmation. There is no automatic fallback to another provider. Your plan’s charges and usage limits may apply.

### Choosing CLI models and reasoning effort

In **Settings → Ask AI**, choose a model separately for **Codex CLI** and **Claude Code**. Your choices apply to the next question and stay saved when you switch providers. Codex suggestions come from its local model catalog when available. Claude Code offers model aliases such as `sonnet` and `opus`. Availability depends on your CLI version and account.

Choose **Custom…** on Mac or type directly into the model field on Linux or Windows to enter another model ID. **Automatic** uses the corresponding `CUEBAR_CODEX_MODEL` or `CUEBAR_CLAUDE_MODEL` environment variable if set. Otherwise the CLI chooses its default.

Set **Reasoning effort** for each tool from **Low** to **Max**. Higher levels take longer and use more of your plan, so Cuebar waits up to 10 minutes instead of 2 from **High** up. **Automatic** leaves the level to the CLI.

Cuebar looks on `PATH` and in common installation folders. On Windows, use native executables. To choose another executable, set `CUEBAR_CODEX_PATH` or `CUEBAR_CLAUDE_PATH` to its absolute path in Cuebar’s environment. Restart Cuebar after changing environment variables.

## Extensions

You choose whether to use Raycast extensions the first time you open Cuebar, and you can change it in Settings. With them off, the Store and extension commands are hidden. On a Mac, the first use downloads the part that runs them, about 20 MB, into `~/.cuebar/runtime`. Turning extensions off removes that download, unless your clipboard history is encrypted, because that needs it too.

Open **Store** to search Raycast's catalog. Return shows the details, and Return again installs after you confirm. `⌘K` has the source, the original listing and uninstall. Uninstalling keeps the extension's settings, and the Store won't remove a copy that has changed.

When an extension you installed has a newer release, the Store and **Manage Extensions** say **Update Available**. Choose `⌘K` → **Update Extension**. Nothing updates by itself, because an update is new code from someone else. Your settings, sign-ins, storage and shortcuts stay, and if the update fails you keep the version you had. Files an extension saved in its own folder are replaced, as in Raycast. To find updates, Cuebar asks Raycast about each installed extension when you open one of these pages, at most once an hour.

**Reinstall Needed** means the extension's code isn't what you installed, so Cuebar won't run it. **Reinstall Extension** downloads it again.

Your search text goes to Raycast. If their catalog is down, you can still use what you've installed and the 20 [bundled extensions](../bridge/STORE.md).

Manage what you've installed in **Settings → Extensions**, or with **Manage Extensions** in the launcher. Turn an extension or a single command off to hide it from search and stop its background work. You can also configure an extension, show its folder or uninstall it there. Extensions that aren't from the Store move to the Trash.

To run one from source, open **Manage Extensions → Open Extensions Folder**, copy its folder in and run **Reload Extensions**. Install its dependencies yourself first. [examples/symbols](../examples/symbols) is a small one to try.

Some extensions, such as Linear, ask you to sign in. On a Mac or Windows your browser opens, and Cuebar keeps the sign-in in your Keychain or Credential Manager. To log out, use `⌘K` → **Configure Extension** → `⌘K` → **Log Out**. On Linux most of these sign-ins don't work yet.

If an extension needs settings first, such as an API key, Cuebar shows them and then runs the command. Extensions that use Raycast AI ask the provider you chose in **Settings → Ask AI**, which can count toward your plan. They can't do that while running in the background.

Some extensions work on the text you've selected in another app. On a Mac that needs Accessibility access. On Windows, Cuebar reads the selection from the app in front, or copies it and puts the clipboard back. Apps that don't share their selection get a copy command instead, and your clipboard is put back afterwards.

Some commands live in the Mac menu bar, or in the Windows notification area, and some run on a schedule. Both start after you run them once, and menu bar items come back when Cuebar restarts. To stop one, select it and use `⌘K` → **Remove from Menu Bar**, **Remove from Notification Area** or **Turn Off Background Refresh**.

Change an extension's settings with `⌘K` → **Configure Extension**. Passwords, tokens and API keys are saved in your system keyring, and a blank password field keeps the saved one. Everything else is plain text in `~/.cuebar/storage`. The [bridge notes](../bridge/README.md) list what works and what doesn't.

## Updates

The macOS download checks for updates once a day and asks before it installs one. Run **Check for Updates** to look now. Updating restarts Cuebar, which clears clipboard history unless it's encrypted.

If you built it yourself, pull and build again.

## Where things are saved

Everything is in `~/.cuebar`. Set `CUEBAR_HOME` to use another folder.

## Coming from Bloodcast

Cuebar was called Bloodcast up to version 0.5. The first time it opens, it moves `~/.bloodcast` to `~/.cuebar` with everything in it. On macOS and Linux a link stays behind, so anything that points to the old folder still works. Saved passwords, sign-ins and encrypted clipboard history come along too, and environment variables that start with `BLOODCAST_` are still read.

Updating keeps the app's file name, so it can still be `Bloodcast.app` in your Applications folder. To change that, quit Cuebar, rename the file to `Cuebar.app` and open it again. If you downloaded Cuebar yourself instead, delete `Bloodcast.app` so you don't run both.

## Data

Emoji names come from [Unicode](https://www.unicode.org/license.txt). Cities come from [GeoNames](https://www.geonames.org) under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), and airports from [OurAirports](https://ourairports.com/data/).

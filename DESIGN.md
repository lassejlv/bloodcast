# Cuebar

Use the platform’s native controls and match the [Raycast Store reference](https://manual.raycast.com/extensions). The launcher is a compact floating panel. Keep its header at 50 pt, standard rows at 40 pt and Store rows at 54 pt with the description directly below the title. Use 24 pt icons, one aligned column for install counts, and circular author portraits in a reserved trailing slot. Keep the filter quiet. The footer has no bar: 36 pt Liquid Glass capsules float 8 pt from the panel edges, the page on the left and the actions on the right, and rows fade out as they scroll beneath them. Labels are 13 pt medium with the main action in full ink and “Actions” at 55%, keycaps are 18 pt outlines, and there is no divider. On the home page the left capsule is a round menu button.

Animate the launcher and its menus in and out, and give navigation a short directional transition. Keep typing and keyboard selection immediate. Show hover on actionable items without moving keyboard selection. Use native Liquid Glass for the macOS dropdown buttons and their menus, not just the launcher background. Respect Reduce Motion and Reduce Transparency.

<!-- 2026-12-26, BLOA-1: Static launcher and borderless filters → animated panels, row hover, and native glass menus. -->

Toasts are their own window, never part of the launcher. Use the 36 pt footer capsule (52 pt for two lines) with a 13 pt medium label, 12 pt below the launcher and centred, or 48 pt above the bottom of the screen when the launcher is hidden. Results and failures from the app and from extensions use the same toast. Show information and success for 2.5 s, failures for 5 s, and running work until it ends. Toasts never take focus, and clicks go through them. Only a toast with buttons takes clicks: an extension can add up to two, as 24 pt capsules after the text with a 12 pt medium label, a flat fill of 8% ink and 14% on hover. They take their room from the text, so the toast is never wider than the launcher. It shows for 5 s, and waits while the pointer is on it. Lasting page state stays in the footer, and so does a copy confirmation.

The permission guide is a 372 × 80 pt glass window that sits 12 pt below System Settings and follows it: the app icon to drag at 48 pt, a 13 pt medium instruction, one 12 pt line at 62% and a quiet “Skip”. It opens only after a click, never by itself at launch. Once macOS allows Cuebar it says so for 1.6 s and closes.

Closing the launcher never loses the user’s place. It reopens on the same page with the search text selected, and starts fresh after 90 s or once an action has finished. Settings stays open next to it, and the shortcut always opens the launcher.

Compact mode shows only the search bar until there is a query: a 52 pt capsule with no footer, menu button or actions. The top edge stays in place when the panel grows.

<!-- 2026-12-26, jam_01MATA4M6Y206NX9YM89WZRZVK: "Make so toasts are a component out from the search window it self both for in app stuff and extenstions" -->
<!-- 2026-12-26, jam_01MATA4M6Y206NX9YM89WZRZVK: "Add a compact and none compact mode for the search window like raycast has" -->
<!-- 2026-12-26, jam_01MATA4M6Y206NX9YM89WZRZVK: "the entire footer should be hidden when compact mode is on btw" (was a 94 pt panel with the menu button and “Show More ↓”) -->

Extension views use the launcher’s own parts: 40 pt rows, 20 pt tags with 6 pt corners in the tag’s colour at 16%, a 300 pt list beside its detail, and a 240 pt metadata column on full pages. Forms use native controls in a 380 pt column with labels right-aligned beside them, and submit with ⌘↵.

While a search is pending and has no usable results, show noninteractive skeletons matching the final rows or grid. Store placeholders reserve the icon, two text lines, download count and author portrait. Never replace real results with skeletons or show “No results” before the search finishes.

<!-- 2026-12-26, BLOA-1: Text-only loading state → placeholders matching the final result layout. -->
<!-- 2026-12-26, BLOA-1: 28 pt vibrancy strips with a divider, clipping the last row → floating glass capsules like Raycast and Tinycast. -->

Match the current glass version of Raycast, and Tinycast where Raycast has no public reference, screen by screen. An answer is a card, never a plain row: 107 pt tall, 16 pt from the panel edges, 10 pt corners. The question sits on the left and the answer on the right in 26 pt medium, each with a 13 pt note at 55% below, and a thin arrow between them. Its heading is “Calculator”. Everything else to try goes under “Use “…” with…” and is marked “Fallback”. The home header shows a quiet “Ask AI” with a Tab keycap instead of a filter.

<!-- 2026-12-26, BLOA-1: Calculator answers as list rows → Raycast’s two-sided answer card. -->

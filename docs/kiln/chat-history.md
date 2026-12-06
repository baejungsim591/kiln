# Chat history

Up and Down in the game's chat field bring back lines you sent, as in a terminal. Your `/` commands are kept for the
next time you play. Client only: the server and other players see nothing different. First built by bisdat (GitHub
issue 44).

## Switching it on
Off by default. In the launcher: **Settings**, Kiln's settings, **In the game**, "Chat history". Or in the game's
`kiln/kiln.json`:
```json
{ "ui": { "chatHistory": true } }
```
Restart the game after a change. kiln.log says at start whether it is on (`ui: chat history on (kiln.json
ui.chatHistory): ...`), and on a game build Kiln has no definitions for yet, that the chat field stays the game's own.

## Using it
- In the HUD chat (Enter) and in the Social tab of the menu.
- **Up**: the line before. **Down**: the line after; past the newest one, the text you had typed comes back.
- Typing, Backspace, Delete, paste, cut, undo or redo in a recalled line keeps your change and starts over from the
  newest line next time you press Up.
- Enter sends the line as usual; Escape closes the chat as usual.
- Up and Down with Ctrl, Shift or Alt stay the game's. While an IME (Chinese, Japanese, Korean input) is composing,
  the arrows stay the IME's.
- Nothing else changes: arrows in play, other text fields, Kiln's own windows and other mods' key bindings get their
  keys as before. While the chat field has the keyboard, Up and Down go to the history only.

## What is kept
| | Kept |
|---|---|
| While the game runs | the last 200 lines you sent, commands and chat |
| After a restart | only lines that start with `/`, the last 200 of them, in `kiln/data/kiln.ui/chat-history.json` in the game folder |
| Never | lines other players sent; lines over 1024 bytes or with control characters; lines with a word that looks like a secret (below) |

A line is never kept, not even until you quit, when it holds one of these words, in any case: `login`, `register`,
`password`, `passwd`, `pass`, `pwd`, `token`, `key`, `apikey`, `secret`, `auth`. Words are runs of letters, so
`api_key` and `password123` count, and `keyboard` or `monkey` do not. A word written together with another
(`myToken`) is not caught: type secrets with care.

The file is plain JSON, oldest first. Delete it to forget your commands, or use **Clear Up/Down history** in the
[chat log panel](#chat-log-panel) (since 0.2.0-dev.32.25). It belongs to the game folder, not to a Steam account or a
server: everyone who plays from this folder shares it.

**Commands that take a secret** (since 0.2.0-dev.32.25). Lines of these commands are never kept, neither in Up/Down
(not even until you quit) nor in the [chat log](#chat-log-panel):
- `/login`, `/password`, `/register` and `/auth`, on every server (Kiln's built-in list, in `kiln-ui.dll`);
- every command the server's mods mark as taking a secret ([For mod authors](#for-mod-authors)). Kiln learns them from
  the server's command list when you join a Kiln server, and lines already kept are dropped then. On a server without
  Kiln, or with a Kiln from before 0.2.0-dev.32.25, only the built-in list applies.

## Ctrl+R reverse search (issue #44, Phase 1c)

With **Chat history** enabled, press **Ctrl+R** while typing in the HUD or Social chat to search the same submitted
lines available to Up/Down. Search is local and uses the same sensitive-command filter: ordinary chat is available
for this session, and slash commands retained from earlier games are available too.

- Type to filter by case-insensitive ASCII substring (non-ASCII text matches exactly). Each distinct line appears
  once, at its latest position. The search text stays in a private query buffer; the game's draft is untouched.
- **Ctrl+R** again or **Down** moves to the next older match. **Ctrl+Shift+R** or **Up** moves newer. Clicking a row
  picks it, as Enter does.
- Characters typed with AltGr (Ctrl+Alt: `@`, `€`, `{` on many keyboards) go into the query too. Alt shortcuts
  (Alt+Tab, Alt+F4) still reach Windows.
- **Enter** or **Tab** puts the selected line into the original chat edit **without sending it**. Press Enter again to
  send as usual. **Esc** cancels search with the original draft intact.
- Search takes precedence over Tab completion until it closes; accepting a match does not reopen suggestions until
  you manually edit the line. Alt+Tab, losing input focus, closing chat or starting an IME composition cancels search.
- This uses the existing `ui.chatHistory` setting. It needs no server, new persistence, or public mod API. Query
  contents and matches are never logged.

## Chat log panel
Since 0.2.0-dev.32.25 (issue #44). With the chat field ready for typing (HUD chat or the Social tab), press **PageUp**
to open the chat log: the chat lines of this game session, newest at the bottom, in a panel above the chat field. It works on every
server (vanilla, EMF and Kiln) and in offline worlds, and changes nothing for the server or other players.

- **Up** / **Down** choose a line; **PageUp** / **PageDown** move a page; the mouse wheel scrolls.
- **Type** to search (upper and lower case are the same). The newest match is chosen first. What you typed in the chat
  stays as it was.
- **Tab** / **Shift+Tab** (or a click on a chip) switch the filter: **All**, **Players** (what players said),
  **Server and mods** (server notices, joins and leaves, Kiln's and mods' lines), **Mine** (your own lines).
- **Enter** puts the chosen line's text in the chat field (without the speaker's name) and closes the panel. It is not
  sent: press Enter again to send it, or edit it first.
- **Ctrl+C** copies the chosen line as shown.
- **Esc** clears the search; with no search it closes the panel; another Esc closes the chat as usual.
- **Clear** (top right) empties the chat log. The game's own chat is not touched.
- **Clear Up/Down history** (beside Clear, shown while the [chat history](#switching-it-on) is on) forgets every line
  Up and Down bring back, and Ctrl+R's too, and empties `chat-history.json`. It asks first: **Forget them** clears it,
  **Keep** (or Esc, or B) leaves it as it was. The chat log itself is not touched.
- Lines from mods keep their colours and styles. Pointing at a word shows its hover text, and clicking a clickable word
  does what it does in the chat ([Clicking lines](#clicking-lines-from-the-server-020-dev3211)), as long as you are
  still on that server.
- A line saying "Another server or world" marks where you changed server or world.
- While the panel is open, Tab completion's matches are hidden (Tab switches the filter instead). While a Ctrl+R search
  is open, PageUp stays the search's. An open line's choices list keeps its navigation and pick keys.
- Closing the chat, switching server or world, losing window focus, or starting an IME composition closes the panel.

**Another key.** The panel's key is **Chat log (in the chat field)** in the Kiln menu's **Keys** page (group Kiln).
You can choose a keyboard key or key combination, or a controller button combination (for example LB + X). An open
Ctrl+R search and a line's choices list keep their keys first. The mouse can't be used: the chat field doesn't get
mouse buttons. Outside the chat, the key stays the game's.

**With a controller.** Once you bind a controller button to it: the D-pad chooses, LB / RB (L1 / R1) move a page,
A (Cross) puts the line in the chat, X (Square) switches the filter, B (Circle) goes back. Searching needs a keyboard.

**What is kept.** The last 2000 lines this game received (200-10000: `"chatLogLines"` in `kiln/kiln.json`'s `"ui"`),
in memory only: nothing is saved to a file or written to `kiln.log`, and it is gone when you quit. It needs **Chat log**
and **Chat completion** on (both on by default; launcher **Settings**, Kiln's settings, **In the game**).

## Offline worlds
Since 0.2.0-dev.32.11 the game's own chat works in a world you play **offline** (single player with the session mode
Offline), with the same key and window as online. On its own the game has no chat there: it neither shows the chat nor
opens it, and it does not send what you type. Kiln opens it and handles what you send itself, inside the game; nothing
goes over a network and nothing is sent through Steam.
- **Enter** (or your key for the chat) opens the chat as online; Escape closes it.
- **Commands** (`/help`, `/creative`, ...) run as if you had typed them on a server: as your character, with the host's
  rights, through Kiln's commands, Kiln mods' and EMF mods' (kiln-emf). Their replies show in the chat.
- **Other text** shows in your chat only, as `YourName: text` (there is nobody else in an offline world). It is not
  sent anywhere and mods' chat handlers do not see it.
- **Mods' messages** to you (Kiln mods' `Chat.Tell`, `Chat.Broadcast`, command replies, EMF mods' chat messages) show
  in the chat, as in a hosted world.
- History, Ctrl+R, Tab completion and the command browser work as online.
- A `/` line that names no Kiln command goes on as typed, as on a server, so another loader's command (an EMF mod's)
  still works. When nothing took it, you get Kiln's "Unknown command '/x'. Type /help for a list." (only you); your
  line itself is not shown.
- The Social tab's chat stays the game's: offline the game does not open the Social screen.
- The game's "Hide text chat" option still hides it.

It is on by default. To keep an offline world without chat: launcher **Settings**, Kiln's settings, **In the game**,
"Offline chat", or `{ "ui": { "offlineChat": false } }` in `kiln/kiln.json`; restart the game after a change
(`KILN_CHAT_OFFLINE=1` / `=0` wins, for testers). kiln.log says at start whether it is on
(`ui: offline chat on: ...`). On a game build Kiln has not been measured on, it stays off on its own (`ui: offline chat
unavailable: this game build is not one chat.ui.offline was measured on`) and an offline world has no chat, as in the
game. Online and in worlds you host for others nothing changes: the game's chat is the game's.

How it works: [docs/re/chat-input.md](../re/chat-input.md#offline-worlds); the server side:
[services/chat.md](services/chat.md#offline-worlds).

## With a controller or on a Steam Deck
Since 0.2.0-dev.32.11 (#44 phase 5). While the game's chat field has typing focus (the HUD chat or the Social tab), a
few controller buttons do what their keys do. Each is taken from the game only when it does something; every other
button stays the game's.

| Button (Xbox / PlayStation) | Does | Only when |
|---|---|---|
| D-pad Up / Down | the line before / after ([Using it](#using-it)); with the match list open, the match before / after | history is on, or the list is open |
| RB / R1 | puts a match in, then the next one, as Tab | matches are showing ([Tab completion](#tab-completion)) |
| LB / L1 | the match before, as Shift+Tab | matches are showing |
| B / Circle | closes the match list, as Esc | the list is open (otherwise B is the game's: it closes the chat) |
| Y / Triangle | opens the game's own controller keyboard for the line, with the line already in it: on a Steam Deck and in Big Picture, Steam's full-screen keyboard. Confirm sends the line, cancel closes the chat | the game build is one Kiln has the keyboard's definitions for |

- With a shoulder button or trigger held, the buttons stay the game's (and your key bindings').
- The match list's hint shows the controller's buttons when you used the controller last.
- The game itself opens Steam's keyboard in the Social tab's chat, but not in the HUD chat: there **Y** is how to get
  it. Steam's own keyboard (Steam + X on a Deck) works as before, and types like a keyboard, so Tab, the arrows and
  Ctrl+R work through it too.
- Ctrl+R search needs a keyboard (its search words are typed).
- **Commands** in the Kiln menu work with the controller; after **Use**, open the chat: the command is in the field,
  Y adds the rest in Steam's keyboard.
- Opening the chat is the game's own chat key or action (Enter on a keyboard). If your controller has no button for it,
  give one in Steam Input (for example a Deck back button as Enter), or use the Social tab.
- Offline worlds: the same.
- To switch the buttons off: `{ "ui": { "chatPad": false } }` in `kiln/kiln.json`, restart the game
  (`KILN_CHAT_PAD=1` / `=0` wins, for testers). kiln.log says at start: `ui: controller buttons in the chat on (...)`.
  On a game build without the keyboard's definitions Y stays the game's and the line says so; the other buttons work.
## Clicking lines from the server (0.2.0-dev.32.11)
On a Kiln server (and in worlds you host or play offline), mods can make their chat lines clickable. Open the chat and
point at such a line: its choices show at once in a small list touching the line, each with what it does ("Click to run
/home", "Click to copy", "Click to open a link to example.com"). A line with one choice: click the line to do it. A line
with several (since 0.2.0-dev.32.13): click a row, or click the line to keep the list open and pick with Up/Down or Tab
and Enter (a controller: the D-pad and A); Esc (B) closes it, and so does typing in the chat field.
- **Run** a command: the server runs it as if you had typed it, with your rights. It is not added to your history.
- **Put in chat**: the text goes into the chat field, for you to edit and send.
- **Copy**: the text goes to your clipboard.
- **Links** always ask first, showing the site's full name, and only https links open. To turn links in chat off:
  launcher **Settings**, Kiln's settings, **In the game**, "Links in chat", or `{ "ui": { "chatLinks": false } }` in
  `kiln/kiln.json`.
- Mods' own buttons (a "[Claim]" button) run the mod's code on the server. A button that was already used, or is old,
  answers "This button has expired."
- `/help` shows pages with `[< prev]`, `[next >]` and `[browse]` (the Kiln menu's Commands); `/help 2` jumps to page 2.

Players on other clients (vanilla, other loaders) see the same lines as plain text, as before.

## For mod authors
- The history is the player's, and Kiln never reads or logs the text (kiln.log gets counts only). The one API: a
  command that takes a password, a PIN or another secret should be marked sensitive (`Commands.Register(...).Sensitive()`
  or `[Command("login", Sensitive = true)]`, since 0.2.0-dev.32.25). Players' Kiln clients then keep no line of it in
  Up/Down or in the chat log ([Commands that take a secret](#what-is-kept);
  [services/chat.md](services/chat.md#sensitive-commands-since-020-dev3225)).
- It does not see your mod's chat messages or replies, only what the player sends from these two fields.
- Kiln hooks the game's text-field function and acts only on the HUD and Social chat calls (by return address). A
  mod that draws its own text field, or another loader that hooks the same function, is not touched.
- `subscribe_key` handlers do not get Up/Down presses (no modifiers) while the chat field has typing focus. Releases
  always reach everyone.
- Controller presses (`subscribe_key_ex` with `KILN_UI_KEYS_PAD`, `KeyInput.Listen` with `KeyListenFlags.Pad`, "Pad:"
  bindings): D-pad Up/Down, RB, LB, B and Y alone (no shoulder or trigger held) do not reach you while the chat field
  has typing focus and the chat uses them ([With a controller](#with-a-controller-or-on-a-steam-deck)); owners of the
  controller (`kiln.ui.input`) still come first. Releases always reach everyone.
- While Ctrl+R search is open it owns the keyboard: `subscribe_key` handlers and Kiln's key bindings (the menu key
  too) get no presses apart from Alt shortcuts. Releases still reach everyone.

## Diagnostics
Environment variables, for testers; they win over the setting:

| Variable | Effect |
|---|---|
| `KILN_CHAT_HISTORY=1` / `=0` | on / off, whatever kiln.json says |
| `KILN_CHAT_HISTORY_TRACE=1` | with history on: counts and flags in kiln.log (lengths, whether a line was a command), never text |
| `KILN_CHAT_HISTORY_DIAG=1` | watches keys and sent lines without taking any key or keeping anything |
| `KILN_CHAT_INPUT_PROBE=1` | only logs that the HUD and Social chat calls were seen |
| `KILN_CHAT_OFFLINE=1` / `=0` | the chat in offline worlds on / off, whatever kiln.json says ([Offline worlds](#offline-worlds)) |
| `KILN_CHAT_PAD=1` / `=0` | the controller buttons in the chat on / off, whatever kiln.json says ([With a controller](#with-a-controller-or-on-a-steam-deck)) |

## Tab completion
Tab in the same two chat fields completes Kiln commands: `/he` and Tab gives `/help`. First built by bisdat (GitHub
issue 44, pull request 73). On by default since 0.2.0-dev.29.22, and separate from the history. To switch it off:
launcher **Settings**, Kiln's settings, **In the game**, "Chat completion", or `{ "ui": { "chatCompletion": false } }` in
`kiln/kiln.json`; restart the game after a change (`KILN_CHAT_COMPLETION=1` / `=0` wins over the setting, for
testers). Off, Tab and the chat field are the game's own again.
- Start a line with `/`: a list of matches shows above the chat field (command names, subcommands, choices, player
  names, the same as the server's own `/help` knows).
- **Tab** puts the first match in. With one match that's it; with several, the list stays and Tab again puts the next
  one in (it keeps what you typed, so it goes round all of them). Once Tab has put one in, **Up** or **Shift+Tab** puts
  the one before in and **Down** the next (Shift+Tab may be Steam's overlay key; Up does the same), and **Esc** closes
  the list; a second Esc closes the chat as usual. Clicking a match puts it in too. Typing anything starts over.
- Only commands **you** may use are offered: the server answers with your own permissions, so an admin command never
  shows for a guest, and console-only commands never show in chat.
- Only Kiln's commands (Kiln's own and those of Kiln mods). Other loaders' chat commands are not known to Kiln and are
  not offered; they still work as before.
- It needs Kiln on the server (or your own hosted world). On a server without Kiln, or with a Kiln from before
  completion, Tab and the chat field stay the game's own and nothing is asked again until you join another server.
- Tab with no matches showing stays the game's, and so do Up and Down until Tab has put a match in (then the history
  waits until the list closes). Kiln never logs what you type: a `/` line goes to the server only to ask for matches,
  and the server neither runs it nor writes it anywhere.
- On a game build Kiln has no definitions for yet, completion stays off on its own (kiln.log: `ui: chat completion
  unavailable: ...; history unaffected`).
- **Usage hint** (since 0.2.0-dev.32.25). Under the matches, the chosen match's command shows how to type it (for
  example `/zone create <name> [size]`) and what it does: the match the mouse points at, else the one Tab put in, else
  the first. The words come from the same list as the [Command browser](#command-browser), asked once when you join a
  Kiln server. A server without that list (no Kiln, or a Kiln from before 0.2.0-dev.32.4) shows no hint.

How it works and what to check after a game update: [docs/re/chat-input.md](../re/chat-input.md). Definitions:
`sigdb/symbols/client.d/chatui.json` (feature `chat.ui.input`; completion also `chat.ui.completion`). The server side of
completion: [services/chat.md](services/chat.md#tab-completion-in-the-games-chat-kilnchat).

## Command browser

By bisdat ([pull request 169](https://github.com/frostdev-ops/kiln/pull/169), idea #44), since 0.2.0-dev.32.4.
In a world, open the Kiln menu and choose **Commands**, after Server ([the Kiln menu](kiln-menu.md#commands-in-a-world)).
Search at the top of the list, or pick a mod in the selector beside it, and select a command to see its aliases, usage
and arguments on the right. Search accepts command names, aliases, descriptions and mod names; Ctrl+F (or Y on a
controller) focuses it. You can assign an optional key to `kiln.commands` (Kiln's **Commands** under Keys); it starts
unbound.

The server shares only commands and branches your player may use. This includes Kiln and Kiln
mods, not commands from other loaders. If the server doesn't support the browser, `/help` still
works. **Refresh** asks again (at most once every two seconds). The list is kept only for this
connection; a message tells you if it was shortened to fit.

**Copy** copies a usage line exactly as shown, including its placeholders. **Use** prepares only
the literal words before its first argument, closes the menu and says "Open chat to use it".
Open an empty chat field within 30 seconds, then fill in the arguments yourself. Kiln never sends
the command. If you already have a draft, it is preserved and the prepared line is discarded.
Use waits during Ctrl+R search, expires after 30 seconds and is forgotten when you leave or change
worlds. It needs chat completion enabled and a server using `/` as its command prefix.

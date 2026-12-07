# kiln.chat: chat lines and commands

Players' typed lines reach mods before anyone sees them (and can be dropped); mods send server lines to everyone or to
one player; a command registry runs "/name args" from chat and from code (Kiln.Admin, the control folder).
Evidence and offsets: [docs/re/chat.md](../../re/chat.md).

| Layer | File |
|---|---|
| C table | `native/core/abi/services/kiln_chat.h` (`kiln.chat` v1) |
| Native | `native/services/chat/chat.cpp` -> `kiln/services/kiln-chat.dll` |
| Symbols | `sigdb/symbols/server.d/chat.json` (features `chat.receive`, `chat.send`, `chat.players`) |
| Managed | `managed/services/Kiln.Chat` -> `kiln/host/Kiln.Chat.dll` (`Kiln.Chat`, `Kiln.Commands`) |
| Test | `mods/tests/chat-test` |

Server config: `"enableTextChat": true` in `enshrouded_server.json` (clients only send and show text chat then).

## How it looks in game
The game takes a chat line only with a known speaker. A typed line shows as "<speaker name>: <text>"; a notice (the
type of the game's own "Player X joined." lines) shows its text alone. A server line (`Broadcast`, `Tell`, command
replies) is added once per recipient as a notice with that recipient as speaker, sent only to them: each player sees
**"[Server] text"**, with no name in front. `Chat.ServerPrefix` (default "[Server] ") is put in front of it.
`Chat.ServerLines = ServerLineStyle.Spoken` gives the older look, "<their own name>: [Server] text".
`Chat.Say(speaker, text)` adds a line spoken by a player (no prefix), as if they had typed it.

## Receiving
```csharp
Chat.Received += m =>
{
    // tick thread, before the line is shown; m.Player (entity, name, permissions), m.Text, m.IsCommand
    if (m.Text.Contains("badword")) m.Cancel = true;   // nobody sees it, not even the sender
};
```
A player's line arrives in Pre of the server frame it was received in (the chat send step runs after the sim step),
so a non-cancelled line reaches everyone with no extra delay. Handlers are removed when their mod unloads; a handler
that throws 5 times is removed.

## Sending (tick thread)
```csharp
int n = Chat.Broadcast("Restart in 5 minutes");   // players addressed
bool ok = Chat.Tell(player, "Only you see this");  // false: not connected
Chat.Say(player, "I typed this", to: other);        // spoken by player, only `other` sees it
IReadOnlyList<ChatPlayer> online = Chat.Players;    // entity, name, connection, reader, account, permissions
ChatPlayer? p = Chat.FindPlayer("Ali");             // exact name, else unique prefix
```
Text is cut to 1024 UTF-8 bytes per line; "\n" splits it into several lines.

The contract (dev.27, [contract.md](../modding/contract.md)): Kiln.Chat is server side (`[ServerOnly]`). Without the
service the sends throw `KilnUnavailableException` naming `kiln.chat` (a `NotSupportedException`, as before), and
Kiln.Chat lowers the sigdb features `chat.send`, `chat.receive` and `chat.players`; a send before the game server was
seen keeps throwing `InvalidOperationException`. `Chat.TellIfOnline(PlayerRef, text)` reaches a person only while the session
the ref was captured in lasts (false otherwise), so a line sent after an `await` never lands with whoever has that
entity slot now; `(PlayerRef)chatPlayer` gives the person behind a `ChatPlayer`. `CommandResult` implements
`IKilnResult` (`Reason` is its `Error`). `Chat.Received` is not a second event source: its handlers run first in the
dispatch that then posts `ChatMessageEvent`, which starts canceled when one of them canceled the line.

## Rich text (since 0.2.0-dev.32.11)
GitHub issue 44 phase 2. A server line can be a `ChatText`: styled pieces with colours, bold/italic, the game's small images,
and click and hover actions. A player whose Kiln client draws rich lines sees them; **everyone else gets the plain line,
byte for byte the line a string send of `ChatText.Plain` makes** (vanilla clients, other loaders, a Kiln without rich chat or
with it off, an older `kiln-chat.dll`). The members have names of their own (`TellRich`, `BroadcastRich`,
`TellRichIfOnline`, `ReplyRich`, `FailRich`): a method group released in dev.26 gains no overload (the contract), so
`Chat.Tell` and the others stay single-shaped.
```csharp
var line = ChatText.Parse("<gold><b>[Loot]</b></gold> You found <click:run:'/loot claim'><hover:'Claim it'>a chest</hover></click>!");
Chat.TellRich(player, line);               // tick thread; false: not connected (TellRichIfOnline for a PlayerRef)
Chat.BroadcastRich(ChatText.Legacy("&6Gold &lbold&r plain"));
ctx.ReplyRich(ChatText.Of("done").Color(TextColor.Green));  // in a command; ctx.FailRich(ChatText) ends it with a rich error
Chat.Styles.Prefix(ChatText.Parse("<aqua>[MyMod]</aqua> "));  // in front of every rich line this mod sends
ChatClientFeatures f = Chat.ClientFeatures(player);       // Rich | LineColor | Click | Log | NameColor, from the player's client
```
- **The model.** `ChatText` is immutable (not `Text`: every mod's `Mod` class has a `Text(key)` method for its own texts): `ChatText.Of`, `ChatText.Item(ItemId)` (the item's DisplayName), `ChatText.Player(PlayerRef)`
  (the player's name, else "Player"), `ChatText.Key(bindingId)` (the reader's own key label; plain `[Commands]` for `kiln.commands`),
  `ChatText.Image(name)` (`info_circle`, `warning_triangle`, `external_link`, `edit`, ...; a client that does not know the
  name leaves it out), then `Append`, `Color(TextColor)`, `Bold`, `Italic`, `Underline`, `Strikethrough`,
  `OnClick(ClickAction)`, `OnHover(ChatText)`; `Plain`, `Kind`, `Content`, `Children`, `Style` (`ChatTextStyle`), `Click`,
  `Hover`; `ToMarkup()` writes markup `Parse` reads back. Children take their parent's style, click and hover. One
  `ChatText` is one line: line breaks become spaces. `TextColor`: `Inherit`, 16 named colours (`Black` ... `White`, the
  `&0`-`&f` order; the reader's client draws the nearest colour it has) or `TextColor.FromRgb(r, g, b)`.
- **Key labels.** Kiln.Ui feeds a bounded reader-local table on the service tick, using the Keys page's keyboard-layout
  labels, controller chord words and translated Unbound text. Rebinds, profile/layout/language changes and binding unloads
  replace that table; the RichLine body stays unchanged. The native builder escapes the current label when it first
  builds a line. An unknown or oversized binding uses its last dotted segment in title case (`mod.open_menu` → `Open Menu`),
  never the raw dotted id. Plain readers use the same readable fallback in brackets. Already-built markup stays immutable.
- **Markup** (`ChatText.Parse`, `ChatText.TryParse` with the error and its position): `<red>`, `<#ff8800>`, `<color:gold>`,
  `<b>`, `<i>`, `<u>`, `<s>`, `<reset>`, `<click:run|suggest|copy|url:'value'>`, `<hover:'text'>`, `<item:ID>`,
  `<key:binding>`, `<img:name>`; close with `</red>`, `</color>`, `</b>`, `</click>`, ... (or not: the end closes
  them); `\<` is a literal `<`, `\\` a backslash, and a `<` not followed by a tag name is text. An unknown tag is an
  error. `ChatText.Legacy`: `&0`-`&f` (which also end bold and the rest), `&l`, `&o`, `&n`, `&m`, `&r`, `&&`. Kiln never
  parses what a player typed.
- **Clicks** (`ClickAction`): `Run("/cmd ...")` (a command line, at most 256 bytes; the server checks the player's
  permissions as for a typed line), `Suggest(text)` (into the chat field), `Copy(text)` (clipboard), `OpenUrl("https://...")`
  (the client's Open/Copy/Cancel question with the address, https only; players can turn links off),
  `Callback(click => ..., uses: 1, ttl: null)` (your code on the server, since 0.2.0-dev.32.11; see "Clickable lines").
  Clicks need a client with clickable lines (`ChatClientFeatures.Click`).
- **Limits per line:** depth 8, 256 pieces, 4096 UTF-8 bytes of text (1024 per piece), 16 click actions, hover text 512
  bytes. A builder that passes one throws `ArgumentException`; the plain line is cut to 1024 bytes like any line.
- **Who gets what.** For each recipient: if its client's latest Caps (below) says `Rich`, the server's `"rich"` is on, the
  line style is the notice and `kiln.chat` has `send_tagged_by`, Kiln sends the line's pieces (`RichLine`) on
  `kiln:chatlines`, then adds the line itself: the same notice as ever, its plain text, with **tag2 = the line's id**
  (`0x80000000 | n`; tag1 stays 0, so the game's renderer ignores it). Anyone else: the plain line, tag2 0. A line whose
  pieces don't fit the wire (16 KiB) or can't be sent goes plain. The plain text ends with each run click's command in
  brackets (" (/loot claim)") unless `"plainClickHints": false`. `ServerPrefix` and the mod's prefix are in front of both.
  `ServerLines = Spoken` lines are always plain. A rich broadcast goes player by player (a player still loading gets no
  copy); while no connected player draws rich lines it is the plain `Broadcast(string)` call. A hosted world's own player
  gets the pieces in-process, with nothing on the wire. Offline (single player) has no server chat (see "In a game client").
- What other loaders see is unchanged: the line in the game's chat system is the plain text (EMF and ShroudForge hooks on
  `ChatLogAdd` see that); tag2 is the only addition. `Chat.Diagnostics.LastLine().Tag2` reads it back when this build's
  sigdb has `chat/node.tag2`.

## Clickable lines (since 0.2.0-dev.32.11)
GitHub issue 44 phase 3, the server's half. A rich line's click actions work for a reader whose Kiln client has clickable
lines (its Caps says `Click`): the player opens the chat and points at the line, which shows its choices at once (a small
list beside the line in the game's look, one row per action with what it does; since 0.2.0-dev.32.13), and clicks the
line (a single action) or a row. Nothing runs without that click (or Enter on a row of a list the player clicked open).
```csharp
var claim = ClickAction.Callback(click =>
{
    Rewards.Claim(click.Player.Entity);       // tick thread, in this mod's context
    Chat.TellRich(click.Player.Entity, ChatText.Of("Claimed!").Color(TextColor.Green));
}, uses: 1, ttl: TimeSpan.FromMinutes(5));
Chat.TellRich(player, ChatText.Of("Your reward is ready: ")
    .Append(ChatText.Of("[Claim]").Color(TextColor.Gold).OnClick(claim).OnHover(ChatText.Of("Claim the reward"))));
```
- **What a click does.** `Run` and `Callback` go to the server as a `Click` (line id + action index); the server runs only
  what it sent to that player's connection itself. A run line is queued **as typed by that player** (the same path as a
  typed line: `Chat.Received`, `ChatMessageEvent`, Kiln's commands with the player's permissions, kiln-emf's commands and
  the game see a typed line). Loaders that hook the game client's own send (a client-side `QueueChatMessage` hook) do not
  see clicked lines: the line never passes through the client's chat field, and history never records it. `Suggest`,
  `Copy`, `OpenUrl` run on the player's client alone: suggest puts the text in the focused chat field (256 bytes at most
  there), copy uses the clipboard, a link always asks first (Client.OpenUrl's dialog: Open/Copy/Cancel, the full ASCII host,
  https only) and is hidden when the player turned links off (`"ui": {"chatLinks": false}`,
  [client.md](../client.md)).
- **Callbacks** (`ClickAction.Callback(Action<ChatClick> onClick, int uses = 1, TimeSpan? ttl = null)`): run on the tick
  thread in the context of the mod that made the action, for the player who clicked (`ChatClick.Player`, `PlayerName`,
  `PlayerRef`, `UsesLeft`). Each reader of a line has their own `uses` (1-1000; a broadcast gives every player their own),
  within `ttl` (1 s to 18 h, default 10 minutes). After that, and after the mod unloads, a click answers "This button has
  expired." An exception goes to the mod's log. The client never learns what a callback does: on the wire it is kind 4 with
  an empty value.
- **Server rules.** Per connection: the run and callback actions of its newest 512 rich lines (a run line stays clickable
  for 10 minutes, as long as the client keeps the line), 4 Clicks a second (more are dropped), all forgotten when the
  connection leaves. A Click on a line that connection was not sent, on another reader's line, past the line's action list
  or on a client-only action is dropped (one log line per connection, no text logged). A hosted world's own player clicks
  through the same handler, in-process.
- **`/help` in pages.** A player whose client draws and clicks rich lines (`Rich | Click`) gets `/help` as pages: a header,
  8 commands (click one to put it in the chat field), and `[< prev] [next >]` (they run `/help N`) and `[browse]` (opens the
  Kiln menu on Commands). `/help N` shows page N for them. Everyone else (vanilla clients, other loaders, a Kiln without
  clickable lines, the console) gets `/help` exactly as before, and `/help 2` stays an unknown command for them.

### kiln:chatlines (version 1)
An optional channel (`required: false`, `maxMessageBytes: 32 * 1024`), opened with `kiln:chat` (the server console's start,
the client's UI start). `kiln:chat` v1 (Tab completion) stays exactly as shipped. Little-endian Kiln codec; strings are a
varint byte count + UTF-8, valid and with no control characters. Code: `managed/services/Kiln.Chat/ChatLinesProtocol.cs`,
`ChatLinesNetwork.cs`; encoding points: `out/chat-design/WIRE-DECISIONS.md` of the dev.32 wave.
```text
1 Caps     C->S  u8 version (1), u32 flags (1 rich, 2 linecolor, 4 click, 8 log, 16 name colours)
2 RichLine S->C  u32 id, u8 category (0 system, 1 mod, 2 command reply, 3 player, 4 whisper), str owner mod (64 B),
                 Component root, u8 action count (16), Action[count]
Component: u8 kind (0 text, 1 item, 2 entity, 3 player, 4 key, 5 img), str text (1024 B), u8 flags (1 bold, 2 italic,
           4 underline, 8 strike, 0x10 hover is an index), u32 colour (0 inherit, 0x01RRGGBB, 0x02000000 | 0..15),
           hover: u16 pre-order component index when flag 0x10, else str (512 B, plain, empty = none),
           u8 action index (0xFF none), varint child count, children
Action:    u8 kind (0 run, 1 suggest, 2 copy, 3 url, 4 callback, 5 internal), str value (256 / 1024 / 4096 / 2048 / 256 / 256 B),
           u16 ttl seconds (0 unless callback)
3 Click    C->S  u32 id (bit 31), u8 action index (< 16)    (since 0.2.0-dev.32.11; only for run and callback actions)
```
A callback's value is empty; internal action 5 has one value, `commands` (open the Kiln menu on Commands). A client ignores
an action it does not know.
Per line: 16 KiB, depth 8, 256 components, 4 KiB of component text, 16 actions. A decoder refuses the whole message on any
cap, malformed UTF-8, a control character, an unknown kind or flag, a bad colour, an action or hover index past its list,
or trailing bytes other than up to 3 zero bytes (kiln.net pads a game-transport frame to 4 bytes, and a one-frame message
keeps the padding). Caps of a later version are read for their flags. The server keeps each connection's latest Caps
(the connection's player, never anything in the message) and forgets them when it goes; a client sends Caps when the
channel becomes ready and whenever its features change. The client side hands a RichLine's body to its renderer
(`ChatLinesClient`, the client renderer of phase 2). The server encoder always writes the hover as a string.
Tests: `Kiln.Api.Tests` `TextModelTests`, `TextParseTests`, `ChatLinesProtocolTests` (round trips, every cap, the shared byte
vector), `ChatRichServerTests` (the per-recipient decision, vanilla byte for byte, settings, prefixes, the hosted player),
`ChatLinesLoopbackTests` (Caps and RichLine through Kiln.Network's engine), `ChatClickServerTests` (tokens, uses, ttl,
rates, refusals, callbacks once, the hosted click, `/help` pages and the unchanged `/help`); `Kiln.Ui.Tests`
`ChatLineActionsTests` (the client's actions, the links switch, the choices list and its keys); `Kiln.TestKit.Tests` `ChatFakeTests` (a Kiln
without rich chat gets the string line).

### Clickable lines and the chat log on the client (phases 3 and 4, kiln.ui)
The client side of `Click` and `Log` in Caps (lane chat-click-native; code `native/services/ui/chat_click.*`,
`chat_log.*`, `managed/services/Kiln.Ui/ChatLineOverlay.cs`, `ChatLogNative.cs`; game side: `docs/re/chat-input.md`
"Clickable lines and the chat log").
- **Clickable lines.** After each UI frame kiln.ui knows where the game laid out each Kiln line (tag2 = its id) in the HUD
  chat and the Social tab's chat. It checks those rectangles every frame (stacked in line order, starting inside the chat
  field's span, a believable text height, no wider than the viewport): a frame that breaks a rule has no clickable lines
  in that chat and the next frame is checked again (at most four refusal messages per chat per game). Lines the game draws
  off the screen or under the chat field are normal: clickable rectangles are clipped to the screen, above the field and
  within its horizontal span when known. A node taller than the viewport is not clickable. The log's own clip rectangle
  is not available through the current sigdb bindings: a partly scrolled line's hidden part can still be hovered inside
  these bounds. Guarded memory faults or a renderer-frame mismatch turn clicks off for the rest of the game (Caps without
  `Click`); signature/capture checks and the renderer's caller check still protect against a different game layout.
  While the HUD chat's field has typing focus, or the Social tab shows its chat, resting the pointer on a Kiln line that
  has actions highlights it (a faint wash and a gold underline; the line's text stays readable), shows its choices at
  once in a list touching the line (`ChatActionPopup.cs`: the game look's drop-down list, one row per action with its
  label and what it does, as wide as the line at most so it never covers the chat's scroll bar, above the line or below it
  when the chat has no room above, sized to its rows; a single choice is only shown and takes no mouse, so the pointer
  moves on to the next line), and takes the mouse over the line and a list of several only. A click on
  the line runs its only action; with several, the list stays open and takes the chat field's keys through kiln.ui's chat
  key router (chat completion slot op 2 with `list_open` 2; Up/Down and Tab/Shift+Tab move, Enter or the pad's A runs,
  Esc or B closes; none of them reach the game's field, so Enter does not send the line, nor does the held Enter's
  auto-repeat after the pick). Typing in the field closes the list and gives the keys back, so Enter then sends what was
  typed. The list follows its line as the log scrolls and closes when the line leaves the chat. The keys need Tab
  completion on (the default; kiln.ui's chat completion slot); without it the list is mouse only and Esc closes it.
  Before 0.2.0-dev.32.13 the hovered line got an opaque fill (the look's hover colour) that hid its text and a
  "Click for N choices" tooltip. Nowhere else does Kiln take the mouse. A line whose rectangle has no layout
  yet (its first frame) or is more than 12 text lines tall is not clickable. Needs the chat field's rectangle: Tab
  completion on (the default) or chat history on.
- **The chat log** keeps the last lines of the game's chat (every line a server sends this client, and Kiln's own local
  lines) in the game's memory only: nothing is written to a file or `kiln.log`, and it ends with the game. A separator
  marks a change of server or world; a player's line keeps its speaker's name and whether it was the player's own, a join
  or leave notice the text the game drew, a Kiln line its rich pieces. EMF's protocol lines (which kiln-emf takes out)
  never get there. The chat log panel reads it (below). It knows a server's line by the return address of the client
  handler's `ChatLogAdd` call (`chatui/ClientReceiveAddLine`, from `caller()`); behind another module's detour over
  `ChatLogAdd` (Greeneye Loader's own, or a hosted Greeneye mod's hook that keeps Greeneye's own jump) it finds that call
  on the stack as `kiln.chat` does (above), with one `kiln.log` line
  per caller: "ui: chat log: ChatLogAdd is entered through ...", or "... with no game call of it that Kiln can trace" (such
  a line is not kept).
- **The chat log panel** (slice S4.2, 0.2.0-dev.32.24; `managed/services/Kiln.Ui/ChatLogPanel.cs`, the player's side in
  [chat-history.md](../chat-history.md#chat-log-panel)). It opens while the game's chat field has typing focus (HUD chat
  or the Social tab) on the Kiln key binding `kiln.chat.log` (category Kiln, default `PageUp`, `Consume` false so the
  key stays the game's in play; the Keys page rebinds it to any key, a place-based key such as `Backquote`, a `Key223`
  code, a chord, or a controller `Pad:` chord; the mouse and wheel are refused because the chat field gets no mouse
  keys). kiln.ui's chat key router (`native/services/ui/chat_keys.h`) owns the panel's open state and queues its own
  `Log*` actions, separate from completion's and history's, so a key right after the binding already goes to the panel.
  The binding is matched by virtual key or by scan code (the sink now passes the scan code). The chat completion slot
  gained ops 6 (set the binding: code and mods, 0 turns it off), 7 (take one panel action, with the field's snapshot,
  without taking completion's actions), 8 (close) and 9 (put a whole line in the field, any text, with the same
  revision and draft checks as op 3). While open the router takes Up/Down, PageUp/PageDown, Enter, Esc, Backspace,
  Tab/Shift+Tab, Ctrl+C and printable characters (AltGr too); other keys are swallowed except Alt chords; the binding
  closes it unless it is one of those keys. A pad binding is a `Pad:` chord; with the panel open the D-pad chooses,
  LB/RB page, A puts the line in the field, X cycles filters, B steps back. An open Ctrl+R search and a line's choices
  list take their own keys first; completion stands aside while the panel is open. Losing focus, an IME composition,
  or changing server or world closes the panel and retires its queued actions and pending field replacement.
  The panel reads the log through `ChatLogNative` (ops 6 and 7 of the `chat_lines` slot), every 250 ms while open, and
  draws a rich line's pieces from its RichLine (`ChatLinesCodec`) with their colours, bold, italic (drawn upright),
  underline, strike, hover text and click action; a click runs through `ChatLineActions.Activate` only while the line is
  from the current server link and its kept action still matches the logged one. Search is case-insensitive over the
  line as shown (name included); filters: Players (spoken lines), Server and mods (everything else), Mine (own lines).
  Enter puts the message (without the speaker's name), cut to 256 UTF-8 bytes on one line; Ctrl+C copies the line as
  shown. Clear empties the log (`chat_lines` op 7) and does not touch the game's chat. It needs the chat log (`chatLog`)
  and Tab completion (`chatCompletion`, the router's slot) on. Client only, no protocol change: vanilla, EMF and Kiln
  servers and offline worlds all work. No chat text is logged.
- **Switches** (kiln.json `"ui"`, read at start; the environment wins): `"chatClicks": false` or `KILN_CHAT_CLICKS=0`
  (clickable lines off), `"chatLog": false` or `KILN_CHAT_LOG=0` (no chat log), `"chatLogLines": N` (200-10000 lines,
  default 2000). Sigdb features `chat.ui.click`, `chat.ui.log` and `chat.ui.lognames` (the names and drawn notices; without
  it the log keeps its lines and players' lines show a stand-in name). The launcher's Settings show the first two as
  "Clickable chat lines" and "Chat log" (Kiln's settings, In the game; restart the game after a change).

## Hooks and other mods on the same function
`kiln.chat` hooks the game's `ChatLogAdd` and the server frame's receive loop as links of the [kiln.hooks v2](hooks.md)
chain. A player's line is the call that comes **from the receive loop**: the hook tells it by `caller()`, the return
address of the game's call, so another hook on `ChatLogAdd` can sit in front of it without breaking it. (Before dev.21 a
second hook placed in front of `kiln.chat`'s, such as `kiln-emf`'s, made it see that hook's return address, and it no
longer recognised players' lines.) `kiln-emf`'s client hook is ordered after `kiln.chat`'s. An EMF mod's `hook("ChatLogAdd", ...)` or a Shroudtopia mod's
`CreateDetour` is a link of its own and runs before both.

A module that patches the function's entry **outside** the chain (a plain inline hook put over Kiln's, as Radiance's on
`ChatLogAdd` is in a player's `state/hooks.json`) and **calls** its trampoline makes `caller()` that module's return
address, not the game's. A Greeneye mod's hook at the function's start is no longer one: kiln-greeneye makes it a link in
the chain ([greeneye.md](../engines/greeneye.md#kilns-hook-chain)), so `caller()` stays the game's; Greeneye Loader running
by itself, and a Greeneye hook that keeps Greeneye's own jump, still patch outside it. `kiln.chat` then looks
for the game's call behind that code on this thread's stack (`kiln_call_site.hpp`), and takes it only when every frame in
between has unwind data and the exe file's bytes there are a direct call of `ChatLogAdd`. Each such caller (its return
address) is named once in `kiln.log`, at most 8 of each kind: "chat: ChatLogAdd is entered through another module's code
(...)", or "... could not be traced" when the stack cannot be followed or no game call of `ChatLogAdd` is behind it (the
line is then not held back). Without this step the module hid players' lines from `kiln.chat`: typed and shown in the
chat, but no command ran. `kiln.ui`'s chat log does the same for the client's receive call (below).

A line that nobody consumes (an ordinary line, or a slash line naming no Kiln command) is added back in the same Pre,
before the frame's send step, with every original argument (text, type, tags, connection, account and the game's time)
through the rest of the chain, so the game gets exactly what it would have got without Kiln (since 0.2.0-dev.29.17 the
time too; before, an empty one). The line is held rather than passed at once because whether it is a Kiln command, and
whether a handler cancels or rewrites it, is decided by managed code, which runs in Pre and not inside the game's
receive loop. The links after `kiln.chat`'s on `ChatLogAdd` see it then, once; links in front of it saw it when the
game called, and not again. A link that reads `caller()` in that call gets the
record of the earlier game call on the same thread, not a new one. `state/hooks.json` lists the links: labels `chat/ChatLogAdd` and `chat/ChatReceive`.

Evidence: `native/services/chat/tests/run.sh` (Wine, no game) builds the real `kiln.chat`, `kiln-emf` and `kiln.ui` chat
log hook code on one function in the real chain, in four install orders (including an EMF mod's hook in front, added first
or last), with another module's detour over the entry (`foreign`, with and without unwind data) and with a Greeneye mod's
hook through kiln-greeneye's hook owner, added last or first (`greeneye`, `greeneye-first`): a typed line is held
back and delivered, other call sites are not, the chat log keeps the client's receive line and no other, 4 threads x 50
lines are told apart per thread, and an unknown slash line that
the subscriber leaves alone reaches the game in the same Pre with the same arguments as the same line with nobody
subscribed (a link in front sees it once). Managed: `Kiln.Api.Tests` `CommandsTests` (pass-through, the setting, known
commands and usage errors) and `Kiln.TestKit.Tests` `ChatFakeTests` (end to end with fake players).

## Name colours and the extra colours (since 0.2.0-dev.32.11)
GitHub issue 44 phase 5 (lane chat-colors). Both need a Kiln client with rich lines; vanilla clients and other loaders see
the chat exactly as before.
```csharp
Chat.Styles.NameColor(PlayerRef.Of(player), TextColor.Gold);    // this player's name in gold in Kiln clients' chat
Chat.Styles.NameColor(PlayerRef.Of(player), TextColor.Inherit);  // back to the game's own name colour
TextColor c = Chat.Styles.NameColorOf(PlayerRef.Of(player));     // Inherit when no mod set one
```
- **Players' name colours** (ranks, groups, teams; mods decide). `Chat.Styles.NameColor(PlayerRef, TextColor)` colours a
  player's name in their typed lines (`Name: text`), for every reader whose client draws name colours
  (`ChatClientFeatures.NameColor`). The name text and the line stay the game's own: nothing changes in the game's chat
  system, for other loaders or for vanilla clients. A colour stays for the person (Steam id, else character) while the
  server runs and the calling mod is loaded; when several mods colour one player, the latest call wins; any thread.
  Without either persistent id, the fallback is the session entity (including its spawn serial). An account that is
  missing or ambiguous is left uncoloured. Unloading a mod removes its colours; late calls from that mod are ignored. The
  client draws the **nearest colour the game's chat has** (its named styles: about 25 colours with the extra ones below,
  not any RGB) and keeps the game's name colour when none is close (purple, for one). `chat.json` `"rich": false` turns
  them off. The server sends each Kiln client that draws them the table of the players connected now (account hash ->
  colour) when it changes and to a client that comes later (within a second); a vanilla client never gets it.
- **Ten more colours.** The game's markup knows 16 tag aliases; Kiln's client also reaches ten more of the game's own
  coloured styles (`redText`, `orangeText`, `greenText`, `hyperlink`, `emoteChatMessage`, `playerDeathMessage`,
  `playerPingMessage`, `sessionInfoMessage`, `voiceoverInfoMessage`, `secondaryText`, as far as a build has them). A
  span's colour in a rich line (and a name colour) then maps to the nearest of more colours: `TextColor.Gold` can be
  orange, `TextColor.Green` green, and so on. Nothing changes for mods: a `TextColor` is still the colour asked for, the
  client picks what it can draw.
- **How (kiln.ui, `native/services/ui/chat_colors.cpp`, sigdb `client.d/chatui-colors.json`).** The markup's tag parser
  misses an extra style's name; a mid hook at that miss (`chatui/MarkupTagMiss`) answers the style's identifier
  (`namedStyles/redText/redText`, read from the build's `keen::FbUiBundle` through kiln.types), which the game's text system
  registered at UI start, so the tag resolves through the game's own style lookup; Kiln closes such a span with
  `</style>`, the parser's generic close. A second hook (`chatui/MarkupCloseMiss`) lets `</redText>` close too (the
  game's name format closes with the alias). Before any of it, kiln.ui checks on the running build that the parser's own
  aliases resolve the same way (each builtin's identifier is its alias path and is in the bundle's registered style list)
  and that each extra style has exactly one entry in that list and a font when its font is active. A third hook
  (`chatui/NameStyleReturn`, in the chat line renderer, a player's typed line only) puts the nearest style's alias where
  the game puts `chatNameSelf` / `chatNameOther`, for a speaker the
  server listed. Off: `kiln.json` `"ui": {"chatColors": false}` or `KILN_CHAT_COLORS=0` (both parts), rich lines off, a
  build without `chat.ui.colors` (extra colours) or `chat.ui.namecolor` (name colours), a fault or a frame not as the
  build says (that part, for the process), or a game that ended while they were drawn (`kiln/state/chat-colors.trying`,
  for one start). After an extra-colour parser fault, new rich lines use builtin aliases; cached lines that need an
  extension tag use their plain fallback without invalidating markup the game may still hold. Other rich lines stay rich.
  The crash guard's marker is written before any substitution can pass, even on another parser thread. The Caps flag
  `NameColor` follows the name part, so a server sends tables only to clients that draw them.
- **kiln:chatlines message 5 NameColors** (S->C): u16 count (at most 256), then count x {u64 account hash, u32 colour
  (`TextColor.Value`: exact or named, never inherit)}; accounts non-zero and unique; the whole table each time (an empty
  one clears it); up to 3 zero padding bytes, nothing else after. kiln.ui refuses a table that breaks a rule (the old one
  stays). An older Kiln never asks for it (no Caps flag 16) and never gets it.
- Tests: `Kiln.Api.Tests` `ChatNameColorsTests` (the message and its shared byte vector, the API, the table, who gets
  which table), `Kiln.Ui.Tests` `ChatNameColorsBridgeTests`; `native/services/ui/tests/chat_colors_test.cpp` (the table,
  the extra styles' checks on a fake bundle, the three hooks on a fake frame), `chat_colors_guard_test.py` (production
  guard functions with fake disk I/O), `chat_rich_cache_test.cpp` (cached extension markup after a fault),
  `chat_colors_sigdb_test.py` (the names on clients 26430625, 27054636, 27063612).

## Commands
```csharp
Commands.Register("time", ctx =>
{
    if (ctx.Count == 0) { ctx.Reply($"it is {Time.State.Clock}"); return; }
    if (!Time.TryParse(ctx.Arg(0), out var h)) ctx.Fail("try 7:30 or noon");   // ends with an error message
    Time.Set(h);
    ctx.Reply($"time set to {Time.Format(h)}");
}, CommandPermission.Admin, usage: "[time]", description: "shows or sets the time of day", "t");
```
- Chat: "/time 7:30" runs the handler as the player; the line itself is not shown (set `ctx.KeepLine = true` to let it
  through). Replies go to the player. A known command (name or alias) with wrong arguments gets its usage error, and
  the line is not shown. `/help [command]` is built in.
- A slash line naming **no Kiln command** passes through untouched (default since 0.2.0-dev.29.17): the game's chat and
  whatever else reads chat (EMF Lua mods, Shroudtopia, Flame, a native mod) get it exactly as if Kiln weren't there, with
  no reply from Kiln. Kiln never swallows other loaders' commands. Kiln's "Unknown command '/x'. Type /help for a
  list." reply, which eats the line, is a server setting: `"unknownCommands": "reply"` in `kiln/config/chat.json`
  ([Server settings](#server-settings)). `Commands.UnknownCommands` (`UnknownCommandPolicy.PassThrough` /
  `Reply`) reads the value in effect; a mod may set it in code, but the server's chat.json, when it sets the key, wins.
  Commands run from the console, the control folder or code (`Commands.Execute`) still report unknown names as errors.
- Since **0.2.0-dev.32.16**, names and aliases may start with one `/`: register `/set` for `//set`, or alias a normal
  command as `/s` for `//s`. Both plain and typed registrations work. Check `Commands.DoubledPrefixAvailable`
  (`chat.double_prefix`, managed, static, no native/game dependency). A registered alias keeps its primary command's
  permissions; a leading-slash primary has its own node such as `mymod.command./set`. **Unregistered `//` lines stay
  ordinary chat exactly as typed, even with `unknownCommands: "reply"`.** Console files run registered doubled-prefix
  commands but keep other `//` comments. No EMF parser change is needed. Details: [Commands](../commands.md#worldedit-style-doubled-slashes-since-020-dev3216).
- Code: `CommandResult r = Commands.Execute(CommandSource.Console, "time 7:30");` (tick thread). `r.Found`, `r.Denied`,
  `r.Ok`, `r.Error`, `r.Output`, `r.Text`. Sources: `CommandSource.Console` (admin), `CommandSource.Remote("dashboard",
  admin: true)`, `CommandSource.ForPlayer(entity)`.
- Parsing: spaces separate, "double" / 'single' quotes group, backslash escapes. `ctx.Args`, `ctx.Arg(i)`,
  `ctx.ArgOrDefault(i)`, `ctx.Int(i)`, `ctx.Double(i)`, `ctx.Bool(i)`, `ctx.Player(i)` (id or name), `ctx.Rest(i)` (raw
  text from argument i), `ctx.ArgText`. Bad arguments raise a usage message ("...; usage: /time [time]").
- Permissions: `Everyone`, `Admin`, `Console` (never from chat). A player is admin when
  `Commands.SetAdminCheck(src => ...)` says so (the players service or Kiln.Admin should install one, e.g. from
  `Players` admin flags); without one, when their user group has `canKickBan`.
- Ownership: commands, handlers and the admin check belong to the mod that registered them and are dropped when it
  unloads (hot reload included: `reload-test chat-test 5` -> 0 leaked contexts). Names are case-insensitive; another
  mod's name throws, the same mod registering again replaces it. `Register` returns a disposable registration.
- Kiln's shared commands: a service's command tree that mods ask for (`CreatureAdminCommands.Register()`,
  `BuildCommands.Register()`) belongs to Kiln (owner `kiln`, node `kiln.command.<name>`). It is added once, however
  many mods ask, stays while one of their registrations is held, and goes when the last one is disposed or its mod
  unloads. Its handlers run as Kiln. Since 0.2.0-dev.32.16 Kiln holds `/build` itself from its first service tick, so
  it never goes ([build.md](build.md#commands-build-admin-only)).
- Which lines Kiln.Chat takes: Kiln.Chat subscribes to kiln.chat once a mod asks for players' lines (a `Received`
  handler, a command of its own, a share of a Kiln command, `Diagnostics.Inject`), and from then on takes every line.
  Kiln's own commands, registered with no mod, did not subscribe, so on a server where no mod asked they were not in the
  chat (only the console folder ran them). Since 0.2.0-dev.32.16 Kiln subscribes for `/build` in every world, but until
  a mod asks it takes only the lines that name `/build`: every other line, Kiln's other commands (`/help`, `/types`,
  `/component`, `/quests`, `/kick` ...) among them, goes on to the game untouched, as before.
- Handlers run on the tick thread in their mod's context (Scheduler, `await`, services attribute work to that mod).

### Sensitive commands (since 0.2.0-dev.32.24)
A command that takes a password, a PIN or another secret should say so. Players' Kiln clients then keep no line of it:
not in the Up/Down chat history (not even until the game quits), not in its file, and not in the chat log or its panel
([chat-history.md](../chat-history.md#what-is-kept)).

```csharp
Commands.Register("login", ctx => Accounts.Login(ctx.Source.Player, ctx.Arg(0)), usage: "<password>", aliases: ["signin"])
    .Sensitive();

public sealed class VaultCommands
{
    [Command("vault open", Sensitive = true)]   // on any method of a command: the whole command
    public string Open(int pin) => Vaults.Open(pin);
}
```
- `CommandRegistration.Sensitive()` marks the command (all its subcommands and aliases) and returns the registration;
  `[Command(..., Sensitive = true)]` does the same for a `RegisterAll` command. `CommandInfo.Sensitive` reads it
  (`Commands.Find("signin")!.Sensitive`). It changes nothing on the server: the command runs, replies and logs as before.
- How the client learns it: with its [command list](#command-browser-kilncommands) the server sends kiln:commands
  message 3, the names and aliases of the sensitive commands **this player may use** (an admin command's name never
  reaches a guest). kiln:chat (version 1) is not changed. A client asks for the list once when it joins a Kiln server.
- Older clients drop message 3 unread and read the list as before. An older server (or one without Kiln) sends none,
  so only the client's built-in list applies: `/login`, `/password`, `/register` and `/auth`, matched in any case, on
  every server (`native/services/ui/chat_sensitive.h`).
- How a line is matched: the way Kiln.Commands itself reads it. After the server's prefix, the first word is read like
  the command parser reads it, so quotes and backslashes count (`/"login" x` and `/log\in x` are `/login`), any
  whitespace ends the word, and names and aliases match in any case. The chat history and the chat log use this same
  rule.
- Limits: at most 512 names of at most 48 UTF-8 bytes with no spaces or control characters; others are left out.
- More than 512 names: the server sends the first 512 (sorted) and sets message 3's **overflow flag**. A client that
  sees it treats **every** line after the server's prefix as sensitive for that server link, so none of them is kept.
  The built-in list works as before. The flag counts only the names this player may use.
- The client's own Up/Down history also drops any line with a word that looks like a secret
  ([chat-history.md](../chat-history.md#what-is-kept)); `Sensitive()` covers the chat log too, and commands named
  otherwise (`/pin`, `/setadminpw`).

## Tab completion in the game's chat (kiln:chat)
The client's Tab completion ([chat-history.md](../chat-history.md#tab-completion), GitHub issue 44, pull request 73)
asks the server for matches over Kiln's own network channel `kiln:chat` (version 1, `required: false`: vanilla
clients and servers, and Kilns without it, join as before). Code: `managed/services/Kiln.Chat/ChatCompletionNetwork.cs`.
- **Messages.** Request (1, to the server): an id and the line, at most 256 UTF-8 bytes, starting with `/`, no control
  characters. Reply (2, to that client): the same id and line, the UTF-8 byte offset where the completed word starts,
  and at most 20 suggestions of at most 128 bytes each. The client drops a reply whose id or line is not the one it
  is waiting for, or whose offset falls inside a character.
- **Permissions.** The server answers with `Commands.Complete(CommandSource.ForPlayer(player), line)`, where the player
  is the connection's own (`NetContext.Player`), never anything in the message. So a player is offered only the
  commands, subcommands and arguments they may run; `Console` commands never. Nothing is executed: completion only
  reads the command tree. Mods' commands registered with `Commands.Register`/`RegisterAll` take part with no extra
  code; their argument completions are offered too.
- **Limits.** 10 requests a second per connection (more are dropped without a reply); the handler runs on the tick
  thread, without disk I/O, and logs only an exception's type (never the line).
- **Hosted worlds.** The hosting player's own requests go through a local queue to the same handler on the server
  tick, with the host's player and its own rate bucket.
- **A server without the channel.** The client stops asking on that connection after the first refused send and asks
  again on the next one.
- Tests: `Kiln.Api.Tests` `ChatCompletionProtocolTests` (bounds, UTF-8, stale replies) and `ChatCompletionServerTests`
  (a guest is not offered an admin command, console commands are never offered, the rate limit, the hosted path).

## Server settings
`kiln/config/chat.json` (the config folder: `kiln/config`, or the active profile's configDir). Optional; unknown keys
are ignored; read when first needed and again whenever the file changes, so an edit applies without a restart.

```json
{ "unknownCommands": "reply" }
```

| Key | Values | Default | What it does |
|---|---|---|---|
| `unknownCommands` | `"passThrough"`, `"reply"` | `"passThrough"` | What a chat line naming no Kiln command does. `passThrough`: it reaches the game and other mods untouched, no reply. `reply`: Kiln eats it and tells the player "Unknown command" (the behaviour before 0.2.0-dev.29.17); other loaders' slash commands then never reach them. |

| `rich` | `true`, `false` | `true` | `false`: every line goes plain to everyone (no `kiln:chatlines` RichLine). Since 0.2.0-dev.32.11. |
| `plainClickHints` | `true`, `false` | `true` | A rich line's plain text ends with each run click's command in brackets, " (/home)". Since 0.2.0-dev.32.11. |
| `prefixes` | `{ "<mod id>": "<markup>" }` | none | The prefix of a mod's rich lines (`ChatText.Parse` markup; `"kiln"` for Kiln's own), over the mod's own `Chat.Styles.Prefix`. String sends are not changed. Since 0.2.0-dev.32.11. |

A bad value is logged (`kiln.chat: .../chat.json: unknownCommands must be "reply" or "passThrough" ...; ignored`) and
the default applies.

## C (native plugins)
```c
const KilnChatApi* c = api->service(KilnStr{"kiln.chat", 9}, 1);
bool KILN_CALL on_line(const KilnChatMessage* m, void* user) { return false; /* true = consume */ }
c->subscribe(owner, &on_line, NULL, &handle);
c->send(0 /* everyone */, KilnStr{"[Server] hi", 11}, &delivered);   // tick thread
c->say(speaker, text, 0);
c->players(buf, 64, &count);
```
`inject(connection, text)` and `last_line(...)` exist for tests (a line queued as if typed, the newest inbox line;
`KilnChatLineInfo.tag2`, since 0.2.0-dev.32.11, was `reserved`). `send_tagged_by(owner, to, text, tag2, delivered)`
(since 0.2.0-dev.32.11, after `inject_by`; check `header.size`) is Kiln.Chat's own: the notice with a rich line's id as
tag2.

## Client checklist
Lab: `tools/lab/lab.sh start chat` (port 25720, text chat on), join with the Admin password from its
`enshrouded_server.json`. chat-test registers `/kt-say`, `/kt-all`, `/kt-time`, `/kt-echo`, `/kt-keep`.
1. Type "hello": everyone (you too) sees it, unchanged, at once.
2. `/kt-say hi`: you see "<you>: [Server] you said: hi"; the "/kt-say hi" line is shown to nobody.
3. `/kt-all hi` with two players: both see "<own name>: [Server] <you> says: hi".
4. `/nope`: "[Server] Unknown command '/nope'. Type /help for a list."; `/help` lists the commands.
5. `/kt-time 22:00` as Admin works; as Friend/Guest: "You may not use /kt-time."
6. `/kt-keep x`: the line is shown to everyone and you get "[Server] kept".

## In a game client (hosted worlds)
- `client.d/chat.json` re-cuts the receive-call pattern for the client build (it also captures `chat/gs.chat`).
- When the game closes the server world, the GameServer pointer and lines queued for that world are dropped; ChatReceive
  gives the next world's GameServer at its first call.
- The console folder (`kiln/control/console/*.cmd`) works in every hosted world: its lines run as the console acting as
  the host's own character once it is in the world, so commands that need a player work there
  ([commands.md](../commands.md#console-folder-and-kilnctl-cmd)).

## Offline worlds
On its own the game has no text chat in a world played offline (session area Offline): it does not draw the HUD chat,
Enter does not open it, and it drops a typed line instead of sending it (docs/re/chat-input.md, "Offline worlds").
Since 0.2.0-dev.32.11 Kiln opens the game's own chat there ([the player's page](../chat-history.md#offline-worlds)) and
takes what the player sends (lane chat-offline; no mod API change). The world's server runs in the same process, so all
of this is local: no network send, no Steam call.

| Layer | What | File |
|---|---|---|
| kiln.ui (native) | three mid hooks, only where the game's own `play.online` byte says offline: the HUD draws its chat, Enter opens it, and HudChatWindow's call of QueueChatMessage is skipped with the line taken into a queue (16 lines, 1024 bytes each) | `native/services/ui/chat_offline.cpp`, `chat_offline.h`; sigdb feature `chat.ui.offline` (`client.d/chatui.json`, qualified per measured build) |
| Kiln.Ui | on the world's tick: tells kiln.ui whether Kiln.Chat can take lines, hands each line to Kiln.Chat | `managed/services/Kiln.Ui/OfflineChatBridge.cs` |
| Kiln.Chat | a command line: `Chat.Diagnostics.Inject(connection of the local player, line)`, so `Chat.Received`, Kiln's commands and every kiln.chat subscriber (kiln-emf's EMF commands) get it exactly as a typed line on a server, at the next step; other text: a notice "Name: text" to the local player only (no `ServerPrefix`, no handler, nothing typed) | `managed/services/Kiln.Chat/OfflineChat.cs` |

- What shows: the game lists only notices (type 4) while its text chat is off, which it is offline, and only lines whose
  speaker it knows: Kiln's server lines are notices spoken by their recipient, so `Chat.Tell`, `Broadcast`, command
  replies and EMF mods' `chat_tell` show offline unchanged. Typed lines (`Chat.Say`, a slash line no one consumed) do
  not show offline.
- A slash line naming no Kiln command (under the default `unknownCommands: passThrough`) is injected as typed, so
  kiln.chat's other subscribers (kiln-emf) may take it. Only kiln.chat knows whether one did: OfflineChat notes its
  Consumed counter when the line reaches Kiln.Chat and looks again on the next service tick; unchanged, the player gets
  `Commands`' own wording, "Unknown command '/x'. Type /help for a list.", as a notice to them alone (never their line
  echoed). A changed counter (taken, or a later line was) stays silent. With `"unknownCommands": "reply"` Kiln.Chat
  replies itself, as on a server.
- The launcher's Settings show the switch as "Offline chat" (Kiln's settings, In the game).
- kiln.ui opens the chat only while Kiln.Chat can take a line (`OfflineChat.Ready`: kiln.chat is there and the hosted
  local player is in the world's chat players); otherwise, and on a game build `chat.ui.offline` was not measured on,
  an offline world keeps the game's behaviour (no chat). The player's switch: `"ui": {"offlineChat": false}`.
- Online and hosted worlds are unchanged: there the game's `play.online` byte is set and none of the hooks acts; vanilla
  peers, other loaders' chat (EMF `#!emf1` lines, ShroudForge) and the game's send path are untouched.
- Tests: `native/services/ui/tests/chat_offline_test.sh` (the hooks' decisions over fake registers and memory, the
  queue, the private ops), `chat_offline_sigdb_test.py` (every site on 26430625, 27054636, 27063612 with
  `KILN_CHAT_OFFLINE_EXES`), `Kiln.TestKit.Tests` `OfflineChatTests` (end to end on the fake kiln.chat: offline/hosted,
  joined, a player not yet in the chat), `Kiln.Ui.Tests` `OfflineChatBridgeTests`.

## Command browser (kiln:commands)

Since 0.2.0-dev.32.4 (no mod API change; the channel is optional).

The Kiln menu's Commands section (PR #169, by bisdat; on the menu's rail while the game is in a world:
[ui.md](../ui.md#commands-the-command-browser-since-020-dev324)) asks for an index on the separate, optional internal
`kiln:commands` version `1` channel, with `maxMessageBytes: 64 * 1024`. It leaves `kiln:chat`
unchanged. No index is polled in the background or stored on disk. It asks while the section is on screen (the menu
shows Commands, or on an older kiln.ui the old page's Commands tab), and since 0.2.0-dev.32.24 once more when the client
joins a server or world (a kiln.ui with the chat log): the chat's [usage hint](../chat-history.md#tab-completion) and
the [sensitive commands](#sensitive-commands-since-020-dev3224) come from that answer. That first request retries once
after five seconds and then waits for the section to open.

Message bodies use the normal little-endian Kiln network codec; strings have a varint UTF-8 byte
length. The message id is the channel message type, outside the body:

```text
1 IndexRequest C->S: u32 id
2 IndexReply   S->C: u32 id, u8 flags (1 = truncated), prefix (8 B), u16 count (512), Command[count]
3 Sensitive    S->C: u32 id, u16 count (512; bit 15 = overflow), name (48 B)[count]   (since 0.2.0-dev.32.24,
               sent just before its reply, only when the player may use a sensitive command; names: no spaces
               or controls; overflow: more than 512, these are the first 512)
Command: name (48 B), u8 aliases count (8) + aliases (48 B each), description (256 B),
         modId (64 B, grouping only), modName (64 B),
         u8 usage count (12) + usage lines without prefix (256 B each), u8 argument count (16) + arguments
Argument: name (48 B), kind (128 B), description (256 B), u8 flags (1 = optional, 2 = greedy),
          default (64 B, empty = none), u8 option count (32) + options (48 B each)
```

Parenthesised sizes/counts are maxima. The server derives `CommandSource.ForPlayer(ctx.Player)`
on the tick thread: no player means no answer. `Commands.List`, `CommandTree.Usage` and a walk
through `CommandTree.Permitted` supply only permitted commands, usage and argument metadata.
Permission nodes and levels are never encoded. Display names come from the owning mod's
`ModInfo.Name`, or "Kiln" for built-ins. Choices and enums carry option values separately.

One request per two seconds per peer is accepted. Entries are serialized in command-name order,
stopping before the next entry would exceed 64 KiB. Text is shortened on Unicode scalar boundaries;
controls are replaced with spaces. Any shortened text/list or omitted entry sets `truncated`.
The encoder measures and validates before writing; the decoder rejects the whole reply on an
oversized field/count/body, malformed UTF-8, controls, unknown flags or trailing bytes.

The client asks on opening if its last answer is at least 30 seconds old, on Refresh, and when
its server link changes while open. Refresh has a two-second cooldown. After five seconds it retries
once with a new id; after another five seconds it shows No answer and Retry. Only the currently
awaited id and server link can supply a response. Disconnects and world-session changes discard the
index, outstanding request and pending Use. Hosted games use a bounded local slot drained on the
server tick for the actual local player, with the same permission and rate checks.

Message 3 is additive within version 1: a client from before 0.2.0-dev.32.24 has no handler for it and drops it
unread, and an older server never sends it (no names: the client's built-in list only). The client keeps message 3's
names only when its id is the request it is waiting for, from the same server link, and only with the reply that
follows; a stray one is ignored. The overflow flag (bit 15 of the count) keeps the layout. A reader that does not know
the flag sees a count over 512 and rejects the whole message, so it never reads half of it. Only the frame padding of up
to 3 zero bytes may follow the last name; any other trailing byte also rejects the message.

The client checks `Network.Server.State` and
`HasChannel("kiln:commands")` (the negotiated name/version table) before sending. Older/vanilla
servers receive no requests. The index covers only Kiln.Commands, not other loaders' commands.
See [the player guide](../chat-history.md#command-browser) for Copy and Use.

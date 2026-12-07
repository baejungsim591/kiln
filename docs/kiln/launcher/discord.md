# Discord in the Kiln Launcher

The launcher's optional Discord features: the Community page (desktop) and the Community tab (Steam Deck), signing in
with Discord through frostdev.io, "Send to Kiln support", the player's support posts and their replies, known
problems, the tester programme, and Rich Presence. The privacy page that binds all of it: <https://frostdev.io/kiln/privacy>.

Code: `launcher/src/community/` (the UI), `launcher/src/api/commands.ts` (the commands, "community"),
`launcher/src/api/mockCommunity.ts` (the browser mock), `launcher/src-tauri/src/commands/community.rs` and
`launcher/src-tauri/src/community/` (Tauri), `crates/kiln-manage/src/community/` (the logic, tested without Tauri).

## The rules

- **Optional and off by default.** Settings has "Show the Community page" (on by default). Off hides the page, the
  Deck tab, the reply count and every "Send to Kiln support", and the backend refuses every Discord-related request
  before it is sent (`detail.kind` `hidden`). Shown but signed out, with Rich Presence off, the only requests are the
  public news feed and the known-problems list (`GET /feed`, `GET /known-issues`), and only when the page is opened,
  unless the launcher is following reports sent without Discord. Since 0.2.0-dev.32.2, those reports' own keys also let
  the launcher read their replies while the Community page is shown in Settings; no Discord session is sent.
- **Nothing leaves the machine without a click** on a screen that shows what goes. A report is prepared, shown (the
  public post as it will look, the zip with its file list, who sees it) and sent as prepared. A tester's hardware is
  shown before Volunteer.
- **No Discord secret in the launcher.** The Kiln session key the relay hands out at sign-in is kept in the system
  keyring (Linux Secret Service through `secret-tool`; Windows Credential Manager), else in
  `<data>/community-session.json` readable by the user only. Since 0.2.0-dev.32.2, each report sent without Discord has
  its own random key in the owner-only `<data>/community-reports.json`; it never reaches the window. Never a Discord
  token, a bot token, a webhook URL or a client secret. The application's client ID (`1570849158431244459`) is public:
  it names the app for Rich Presence.
  Both key files use owner-only permissions on Linux (0600) and Windows (a protected DACL for your user).
- **Rich Presence** talks only to the Discord app on this PC (its local IPC socket), only while the switch is on and the
  game runs with Kiln. Nothing goes to Frostdev for it. It never shows a server, world, character or mod name; with
  "Show my Crucible pack" also on, the name and page of the Crucible pack being played (nothing else).

## What it does

**Where it lives.** Desktop: "Community", the last word of the header (after Servers), with a flame numeral for new
replies from Kiln support. Deck: a Community tab between Editor and Help, with the same numeral. Both are hidden, with
every "Send to Kiln support", while Settings' "Show the Community page" is off (desktop Settings, Launcher; Deck
Settings). The page and tab: Get help, your support posts, the tester programme, news and events, the Discord account,
Rich Presence with its preview, links, and "What is sent and kept".

**Sign in with Discord** (always through frostdev.io; the launcher never holds a Discord token). Desktop: the dialog
says what Kiln gets ("Also join the Kiln Discord" ticked by default), the system browser opens the relay's page, the
dialog waits and moves on by itself; endings: signed in (a toast), cancelled on Discord's page, timed out after 10
minutes, offline, frostdev.io not answering, each with Try again. Deck: a QR code and a short code for a phone, the time
left, X for a new code; expired, declined, offline. The Deck asks with `join` on, so frostdev.io's Approve page on the
phone offers "Also join the Kiln Discord" (ticked) to a player who isn't in it: the choice is made there. Sign out has no confirmation; "Sign out and forget me" takes the
typed word on the desktop (a tick also deletes the player's support posts from Discord) and a hold on the Deck. It
must reach frostdev.io, so it is off while offline or with frostdev.io not answering; when frostdev.io doesn't hear it
all the same, the key still goes from this PC and the launcher says "Signed out on this PC only" (frostdev.io keeps what
it had: sign in again and forget, or write to admin@frostdev.io). The
page re-reads the account and membership when it opens.

**Send to Kiln support.** Entry points: the Logs page's support report row, Play's problem banners after the fix they
already offer (Kiln is not loading, Kiln did not start, Kiln update failed, No mods loaded), ShroudForge's failed
startup pass on Engines, the crash notice (a banner on Play after the game closed while Kiln wrote a crash report in
that run; a line on Deck Home), the Community page and the Deck's tab and Home. Each preselects a kind. Desktop: write
(one line of up to 90 characters, the kind, up to 1500 more), check what is sent (the public post as it will look, the
zip's size and what was replaced in it, "What's in this report" with a box to leave out each other mod's log
(support-report.md, "What's in this report"), who sees the zip: the Kiln team only, everyone in #support, or nobody
(for a signed-in member; reports without Discord below); what is never in it), sent (Open in Discord for a signed-in
post). Deck: pick what went wrong and when, check and send (Type asks Steam for its keyboard), sent with a
QR code. The report is the existing support report (`kiln_manage::report`), built once when the dialog opens (again
when the player leaves a log out or puts it back) and sent as built. Its public post (`kiln_manage::community::post`) holds the player's words, the kind, the report's findings
and the versions: Kiln, the launcher, the system and the Proton or Wine build, the game's build, how many mods are on.
Never the mod list: a mod is named only when a finding names it. Every error keeps the draft (an optional sign-in
comes back to the check step; membership changed: Join and "I've joined"; offline: Save report; frostdev.io down:
Retry; too many reports: when again and the last post; too big: Send without the zip). A draft with words survives
closing the dialog.

**Sending without Discord. Since 0.2.0-dev.32.2.** No Discord sign-in or membership is needed. Signed out, or signed in
but not in the Kiln Discord, the check step's main button is "Send without Discord"; "Sign in with Discord instead"
is a separate choice while signed out and keeps the draft. A signed-in send refused because membership changed also
offers "Send without Discord". The public post shows the same words, findings and versions, but names nobody. The
zip goes to "The Kiln team only" or "Nobody", never to everyone in #support. With Nobody, report.json alone still
goes to the relay to build the public post; no zip is sent. The Deck offers the same choices, with the zip row cycling
between team and nobody. Sent offers "Show my reports".

The report's "Show a desktop notification when Kiln support replies" choice is on by default, separate from the
signed-in posts' notification setting. A notification says who replied and which report, never the reply's words.
On Linux, its **Show** button brings the launcher forward and opens that report's replies (`kiln://community`, kind
`show`), in either UI. A system without notification actions gets a plain notification. Windows' toast instead opens
the post in Discord: the launcher has no URL scheme of its own to come back through. The report's own notification
switch can be changed later in Your reports.

**Your reports. Since 0.2.0-dev.32.2.** Reports sent without Discord stay on this PC with the Kiln team's replies,
including while signed out. Rows show the title, status, and who replied last and when; desktop rows also show the
reply count. The report id is on hover, not a second line. "Read the replies" expands the team's words on desktop; the Deck opens a
scrollable dialog. Opening them marks them seen locally and clears their unread count in the header or tab. Team
replies show the name, time and an edited mark when present. Other players' messages and attachment files are not
copied into the launcher: it shows counts and offers Open in Discord; a reply whose words the relay could not read
also points there. There is **no replying from the launcher**: "You can't answer here. For more help, join the Kiln
Discord." Both UIs offer the invite and the post's Discord link (QR codes on the Deck).

The desktop row's `···` menu offers Copy link, Turn notifications on or off, **Delete my post** (typed confirmation),
and **Remove from this list**. Delete asks the relay to delete the Discord post, the team's copy of its zip and its
record, then removes the local entry; it needs the service to be available. Remove only drops the local entry and its
key, stops following replies, and leaves the Discord post alone, without a request. On the Deck the report's dialog
has the notification switch, Remove from this list and a hold to delete. Reports the relay no longer knows stay as
last read, marked "No longer followed", without their key. The launcher keeps the newest 20 reports, asks when the
page opens and every 5 minutes while the Community page is shown in Settings (not necessarily open), never less than
5 minutes after the report was sent, last read or last asked about. Attempts are kept before the request, so errors,
page opens and launcher restarts do not bypass that wait. Reports no more than 90 days old are asked about while open,
and for 7 days after Solved or Closed.

**Availability and limits. Since 0.2.0-dev.32.2.** The relay can keep reports without Discord switched off. Its
`403 anonymous-off` means **"Reports without Discord aren't available yet"**, not a broken connection. The draft
stays; Join the Kiln Discord, Sign in with Discord (while signed out), and Save report remain available. The launcher
remembers this answer for an hour: it hides Send without Discord on the next check step and stops background reply
reads rather than retrying the refusal. Saved replies remain readable. Sending without Discord is limited to **2
reports an hour and 5 in 24 hours per network**; the relay also has a shared network limit and a daily limit across
all anonymous reports. A refusal says which limit was reached and when to try again.

**Known problems** (`known-issues`, format in `kiln_manage::community::known`): the launcher keeps the last copy of
the public list, fetched with the news when the Community page opens, and matches it against the report's findings on
this PC. A match shows its fix first (a line to copy, or a button to the mods, Runtime or Logs) with "If this fixes it,
there's nothing to send"; sending stays possible.

**Your support posts**: Waiting, New reply (unread, flame), Replied, Solved, Closed; who replied last and when ("of the
Kiln team" for the Kiln Team role); Open in Discord (the Deck: a QR code); `···` Copy link, It's fixed (the Solved
tag), Delete my post (typed on the desktop, held on the Deck). Opening a post marks its replies seen. The list is read
when the page opens and every 5 minutes while signed in with the page shown. "Tell me when Kiln support replies" (off
by default) adds a system notification with Open in Discord: `notify-send` (or the notification service through
`gdbus`) on Linux, a toast through PowerShell on Windows.

**Testers.** "Help test Kiln" says what this PC can test (FSR 4 on AMD RX 6000 and newer, XeSS on Intel Arc, frame
generation on NVIDIA RTX 40 and 50, the Steam Deck). Volunteer shows first exactly what is shared: graphics card,
driver, video memory, system, how the game runs (`kiln_manage::community::hardware`: sysfs and pci.ids, Mesa's library
name, NVIDIA's version file and `nvidia-smi` on Linux; the display adapter's registry key on Windows; nothing needs new
privileges). A tick (on) switches the launcher to test builds through the existing channel switch. A tester sees the
current test build's checklist with only this hardware's steps ("2 steps are for other hardware"), sets Worked,
Didn't work or Couldn't try with one line per step (on the Deck a pick for what happened), and sends the results
(with a support report for the team only, ticked by default) once every step has one. The attached report is prepared
while the tick is on and the checklist shows its size and files before Send results (the Deck: "What is sent"); it
goes as shown, never built unseen. The team's check mark shows as
"read". Stop testing is in the checklist's `···`, and on the card while no test build is open (the Deck: X, or the
dialog's button with no test build).

**Rich Presence** (`kiln_manage::community::presence`, `launcher/src-tauri/src/community/presence.rs`): one switch,
off by default, with the preview card. While a client game runs with Kiln (its boot.json from this run), the switch is
on and the page is shown, the Discord app on this PC shows "Playing Kiln / Enshrouded with Kiln / N mods on / elapsed"
with Get Kiln and Join the Discord. Never a server, world, character or mod name. The socket: Windows
`\\.\pipe\discord-ipc-N`; Linux `discord-ipc-N` in `$XDG_RUNTIME_DIR` and its Flatpak (Discord, Vesktop) and Snap
folders, then `$TMPDIR`, `$TMP`, `$TEMP`, `/tmp`. Art keys `kiln-hearth` and `kiln-mark` (an activity Discord refuses
for its art goes again without it). Its own thread follows the watcher, tries the socket every 30 seconds while the game
runs, and clears the activity at once when anything ends; it never holds up a start. "Discord isn't running on this
PC" (or Deck) when the switch is on and no socket is there.

**Show my Crucible pack on my Discord profile** (Crucible, DESIGN.md 8; `community.json` `presencePack`, off by
default, usable only with Rich Presence on; the card's second switch, the Deck dialog's "Show my pack"): while the
profile active on the running game is an instance of a Crucible pack (its `pack/instance.json` carries Crucible's
block with a share code or slug), the state line names the pack, "Ember run (12 mods)", and the second button
becomes "Get this modpack" opening `https://frostdev.io/kiln/crucible/p/<CODE>` (else `/kiln/crucible/<slug>`;
`presence::pack_page` checks both, and no other address is ever a button). A pack built or opened from a file on this
PC is never named. The active profile is read again each round, so a profile switch shows on the next one. Still no
party, no secrets, no Ask to Join (the Social SDK is not used). Mock flag `pack`.

**Mock mode** (`?mock=1&discord=<flags>`, `src/api/mockCommunity.ts`): `in`, `empty`, `notmember`, `offline`,
`relaydown`, `ratelimit`, `toobig`, `known`, `nodiscord`, `presence`, `notify`, `cancel`, `expire`, `deny`, `tester`,
`sent`, `read`, `noplan`, `nobuild` (a volunteer gets no checklist), `hidden`; `&problem=crash` (the game runs four
minutes and closes with a crash report) or `&problem=nokiln` (the next Play starts without Kiln);
`__kilnMock.community.{reply, approve, setOnline, setRelay, join, readResults, requests}` and `__kilnMock.crash()`.
Since 0.2.0-dev.32.2, `anon` supplies two reports sent without Discord; `anonoff`, `anonlimit` and `anonall` exercise
the off answer, the two-an-hour limit and the shared daily limit. `anonReply`, `anonGone`, `showReport`, `setAnonOff`
and `setAnonLimit` are the corresponding Community hooks. These cases never call the live relay.

## Privacy

The published privacy page, <https://frostdev.io/kiln/privacy> (18 November 2026), binds these features. "What is sent
and kept" says the handling in short; `unit/community.test.ts` checks its promises and times. Since 0.2.0-dev.32.2,
reports without Discord also pass on the Kiln team's words and fetch those reports' replies while signed out. The
hosted privacy wording for that handling and enabling the anonymous relay are separate owner decisions; changing this
document does not change the hosted privacy page.

- Nothing about the player is sent until they press a button on a screen that shows what goes. Signed out, without
  reports already being followed, the only requests are the public news and the known-problems list when the page
  opens (`tests/community.spec.ts` checks the mock's record of relay calls; the backend refuses everything while the
  page is hidden in Settings). Since 0.2.0-dev.32.2, a report sent without Discord also authorizes later reply reads
  with that report's own key, not a Discord session.
- Sign-in: Kiln gets the Discord ID, name and picture; frostdev.io keeps a fingerprint of the session key (90 days
  unused), the name and picture while signed in. The launcher keeps the session key (keyring, else an owner-only file)
  and the account as last read; sign out removes both here whatever the relay says.
- Reports: the public post as shown; the zip to the team (deleted from their channel after 30 days), to everyone, or
  not sent. Not sent means report.json alone goes to the relay instead, holding only what the post shows (the
  launcher's version without a test build's number, the findings, the versions line's facts; not when it was written),
  so the relay can write the post. The zip is built in memory, never in a shared temp folder. The zip is redacted
  by `kiln_manage::report` (user, machine and Steam names, Steam ID, IP addresses, the home folder in paths); saves and
  mod settings are never in it. Since 0.2.0-dev.32.2, without Discord the post names nobody and the zip can go only to
  the team or nowhere. The relay keeps a fingerprint of the report's random key, the title and state, the report id
  and the Kiln team's replies with their words, until deletion, 90 days after Solved or Closed, or 30 days after the
  launcher last asks. The local key and saved replies stay in `community-reports.json` until removed or displaced by
  newer reports, independently of signing out of Discord.
- Testers: the hardware lines shown, sent by Volunteer only; results to the build's post; an attached report to the
  team only. Stop testing removes the role and the hardware.
- Rich Presence: only to the Discord app on this PC, nothing to Frostdev. With Show my Crucible pack on, also the
  Crucible pack's name and its page.

## The contract with the relay

The relay runs on frostdev.io (the kilnbot repo). Its contract is the relay's own: `docs/relay-api.md` and
`docs/relay-contract.json` in the kilnbot repository. Since 0.2.0-dev.32.2, the launcher's copy has 44 endpoint examples, including the reports
without Discord (43 are launcher calls; `/health` is not). This is how the launcher uses it. The launcher's tests talk
to a fake relay on 127.0.0.1, never to frostdev.io. A copy of the examples is
`crates/kiln-manage/src/community/relay-contract.json`; `community::contract` makes the launcher's call for each one
(all but `/health`, which the launcher never calls) against a strict fake relay that holds every request to the real
relay's rules (unknown fields, queries, bodies on bodiless calls, content types, the session key's form, the uploads'
parts: `testing::relay_rules`) and answers with the example's answer. Update the copy with the relay's file.

The relay's zip check is tried on a real report too. `report::tests::a_real_report_passes_the_relays_zip_check` builds a
report with the launcher's own builder from a fixture install that holds every kind of file a report carries (the mods'
own logs and their `.log.old`, the overlay start guard, the game's GPU lines, XHL-Core's host log, Greeneye's files, the
launcher's logs) and runs the kilnbot repository's `relay/zipcheck.mjs` on its zip with node. `KILNBOT_DIR` is the kilnbot
checkout; without it the test prints that it was skipped and passes. `tools/check.sh` runs it as its optional `relay` stage
when `KILNBOT_DIR` is set; a release check should set it (nothing in this repository sets it for you). A new kind of file in a report must be added to the
fixture (the test names the kinds `file_kind` knows that it lacks), and the relay's check must take it first: the
relay refused every report from 12-06 to 12-07 for want of that, and the launcher said "frostdev.io isn't answering".

**Base address:** `https://frostdev.io/kiln/relay`. It is a setting (`relay` in `<data>/community.json`); only https on
frostdev.io or one of its subdomains is used, so a staging relay can be tried and the session key never goes to
another site. Debug builds can send the same requests in plain HTTP to a relay on this machine with
`KILN_COMMUNITY_RELAY_LOOPBACK=127.0.0.1:<port>` (the `Host` header stays `frostdev.io`); release builds ignore it.

**Every request:** https to that one host through `kiln_manage::net` (no redirects, public addresses only, no proxy,
no cookies, bounded answers: 256 KiB, the known-problems list 512 KiB, anonymous reply histories 32 MiB for up to 20
reports with 50 replies of 4000 characters each). Headers: `User-Agent: kiln-launcher/<version>`,
the release version About shows, such as 0.2.0-dev.29.18, as at sign-in (nothing else about the player or the PC), `Accept: application/json`, and for the session's calls `Authorization:
Bearer <session key>`. JSON bodies are `Content-Type: application/json`.

**Errors** (`{error, message, ...}`; the launcher reads `error`, and `message` only as the reason of a `rejected` refusal) become the kinds the UI words
(`detail.kind`):

| Answer | Kind | What the launcher does |
|---|---|---|
| no answer (DNS, refused, reset, timeout before connecting) | `offline` | "You're offline"; the draft is kept |
| 503 `unavailable`, 5xx, 408, 407 (a proxy on the player's side), 403 `refused` (and a JSON 403 without a reason the launcher knows), a body that is not JSON on a 5xx, a redirect, an answer over its bound | `relay` | "Kiln support can't be reached"; Retry. A blocked account gets this answer too, on purpose (PLAN 7.3) |
| any other 4xx: 422 `bad-zip`, 409, 415, 405, a plain-text or HTML 4xx (`400 bad-request` keeps its kind `bad_request` and gains the same detail) | `rejected` (`status`, `reason`: the relay's `message`, else `reason`, else its `error` code as words; for a non-JSON body its first line unless it is a web page; one printable line without control or invisible format characters, at most 200 characters) | "Kiln support didn't accept the report" and what it said, or its code when it said nothing: the relay answered, so this is not an outage and not the player's connection; the draft is kept; Retry, Save report. The page's "isn't answering" line is not shown. (Before 12-07, a 422 `bad-zip` read as "frostdev.io isn't answering": every report sent from 12-06 until the relay's fix ~11 AM on 12-07.) |
| 403 with a non-JSON body (such as a web security HTML page); JSON 403s keep their existing reason handling | `blocked` | "The request was blocked" before reaching Kiln support; the draft is kept; try again later. Signed-out players can also sign in with Discord and send that way |
| 502 `discord-refused` (`discordStatus`, `discordCode`, `discordMessage`) | `discord` (`limited: false`, `status`, `code`, `reason`: Discord's reason when it is one printable line of at most 160 characters) | "Discord didn't accept the report" with Discord's reason: on Kiln's side, not the player's connection; the draft is kept; Retry, Save report. Not an outage: the page's "isn't answering" line is not shown |
| 503 `discord-rate-limited` (`retryAfter`) | `discord` (`limited: true`, `waitMin`) | "Discord asks Kiln support to wait" and when to try again; the draft is kept; Retry, Save report |
| 401 `signed-out` | `signin` | forgets the session key (signed out) |
| 403 `not-member` | `not_member` | "You're not in the Kiln Discord yet", Join and "I've joined"; Since 0.2.0-dev.32.2, also Send without Discord |
| 403 `anonymous-off` | `anon_off` | Since 0.2.0-dev.32.2: "Reports without Discord aren't available yet"; keeps the draft, offers Discord sign-in or Save report, and quiets background anonymous reads for an hour |
| 403 `too-new` | `too_young` | "This Discord account is too new" (reports from accounts 3 days old and more), Save report; the draft is kept |
| 404 `not-found` | `not_found` | the post is gone (a report prepared over 30 minutes ago, gone from the launcher, is made again for the player to check) |
| 410 `expired` | `expired` | a sign-in that ran out |
| 413 `too-big` (`size`, `limit`) | `too_big` | "The report is too big to send", Send without the zip |
| 429 `rate-limited` (`limit` hour/day/network/anonymous, `sent`, `retryAt`, `lastPost`) | `rate_limited` | "That's a lot of reports", worded for the limit (`detail.limit`): signed in, 3 in the last hour or 10 in 24 hours; Since 0.2.0-dev.32.2, without Discord, 2 an hour or 5 in 24 hours per network. The network's shared daily limit and the `anonymous` daily limit across everyone have their own words. The time until `retryAt` (minutes, else hours); Open my last post (`lastPost` only if it is a `https://discord.com/channels/...` link) |
| 429 `slow-down` | (sign-in poll: still waiting) | |
| 400 `bad-request` | `bad_request` | a launcher bug; shown as the relay's refusal, with its reason, as `rejected` |

Reasons are read with dashes or underscores. The relay chose 502 and 503 for the two Discord answers so a launcher
older than them (0.2.0-dev.29.18 and before) reads them as `relay` and keeps its old words. Ids that go into a path are `[A-Za-z0-9_-]{1,64}` (the relay's are
Discord snowflakes); the launcher refuses anything else before sending.

**Endpoints, as the launcher calls them:**

| Method, path | The launcher sends | It reads |
|---|---|---|
| `POST /signin` | `{mode: "browser"\|"qr", join (desktop: the tick; Deck: always true, the phone page asks), challenge, port? (browser), device: "desktop"\|"deck", version}` | `{id, code, url (https on frostdev.io), expiresAt}` (`pollEvery` ignored: the launcher polls every 2 s on the Deck, every 4 s from 8 s on the desktop) |
| `POST /signin/exchange` | `{id, code (the loopback's c), verifier (the secret)}` | `{token, account}` |
| `POST /signin/poll` | `{id, secret}` | `{state: waiting\|approved (token, account)\|denied\|canceled\|expired}` |
| `GET /me` | | `{account: {id, name, username, avatar, avatarUrl, member, tester}}` (id, name, member, tester are used) |
| `DELETE /session` | | `{ok}` |
| `DELETE /me?posts=1` / `?posts=0` | | `{ok, forgotten}` |
| `POST /reports` | multipart: `draft` `{title (3 to 90), kind, when?, text? (1500, 40 lines), zip: team\|public\|none, known?}` and either `zip` (the report zip, file `kiln-report-YYYY-MM-DD.zip`) or, with `zip: none`, `report` (report.json alone, file `report.json`: `{format, tool, findings, versions}`, `tool` `kiln-launcher <version>`) | `{post, tags, reportId, known}` (post used) |
| `POST /reports/anonymous` (no session; Since 0.2.0-dev.32.2) | the same multipart draft and report as `/reports`, but `zip: team\|none`, never public | `{post: AnonPost, key, reportId, known, tags}`; the key stays in the backend |
| `POST /anonymous/posts` (no session; Since 0.2.0-dev.32.2) | `{keys: [1 to 20 report keys]}`; keys in the body, never the URL | `{posts: [AnonPost\|null]}` in key order; null means no longer followed |
| `POST /anonymous/delete` (no session; Since 0.2.0-dev.32.2) | `{key}` | `{ok}`; an unknown key's 404 also lets the launcher remove its local entry |
| `GET /posts` | | `{posts: [Post], unread}` (posts used; at most 200) |
| `POST /posts/{id}/seen`, `POST /posts/{id}/solved` | no body | `{post}` (not used: the list is read again) |
| `DELETE /posts/{id}` | | `{ok}` |
| `GET /feed` (no session) | | `{releases: [{title, version, date, line, url}], events: [{title, when, where, url}], updated}`; at most 3 releases and 5 events; an event without `when` or `url` is not shown |
| `GET /known-issues` (no session) | | `{issues, updated}` (format: `kiln_manage::community::known`) |
| `GET /tester` | | `{tester, hardware, results: [{build, sentAt, url, read, replied}]}`; a `plan` beside them is read when the relay serves one |
| `POST /tester` | `{hardware: {gpu, driver?, vram?, os?, runner?, covers: ["FSR 4", ...]}, beta}` (the lines the volunteer screen showed; a fact it could not read is left out, the card then says "Not known") | answer not used |
| `DELETE /tester` | | answer not used |
| `POST /tester/results` | multipart: `results` `{build (the build's version), steps: [{id, title, result, note?}]}` and, when ticked, `zip` (the report the checklist showed) | `{result: {build, sentAt, url, read, replied}}` |

`Post` = `{id, title, url: "https://discord.com/channels/<guild>/<thread>", created, status:
waiting|replied|solved|closed, replies, unread, lastReply: {name, team, at} | null, zip}`; a post that breaks the
launcher's limits (title 120, a Discord link) is left out of the list.

Since 0.2.0-dev.32.2, `AnonPost` = `{id, title, url, created, status, reportId, zip: team|none,
replies: [{id, name, at, edited, text, attachments}], others}`. Replies are oldest first, from the Kiln Team role or
the Kiln app only; `text: null` means the relay could not read the words, `attachments` and `others` are counts.
Seen state and notification preferences are local, not fields sent back to the relay. There is no anonymous reply
endpoint.

**The desktop sign-in round trip:** the launcher listens once on `127.0.0.1:<random port>` before `POST /signin` and
opens `url` in the system browser. After Discord the relay sends the browser to `http://127.0.0.1:<port>/done?c=<one-time
code>` (an `id` beside it must match when there is one; the relay sends none, nor an `?error=`, which the launcher would
also read). The launcher answers that request with a small page of its own ("Signed in. You can close this tab and go
back to the launcher."; no redirect) and calls `/signin/exchange` with the code and the secret behind the challenge, so
a program that takes the port or the code gets nothing. Any other request on the port (another path or id, another
`Host` than `127.0.0.1:<port>`, a repeated parameter) gets a 404 and changes nothing; a code the relay refuses (403
`refused`: made up on this PC) is dropped and the attempt waits on; a code the exchange could not take for want of a
network is tried again every 2 seconds. With a port, the relay gives the session only to the exchange; the launcher's
poll from 8 seconds on reads "waiting", or "canceled" after Cancel on Discord's page (how a cancel reaches the
desktop). The listener closes at the attempt's end, at Cancel, offline, a new attempt, and when the page is hidden.
Without a listener (the port can't be opened) the launcher asks without a port and polls from the start: the relay's
page then asks for Approve first.

**The public post** is built by the relay from report.json (the zip's, or report.json alone): the player's line and
words, the kind, the findings (problems, then warnings, then notes), the versions line from report.json's `versions`
object (`{kiln, launcher, os, runner, gameBuild, modsOn, deck}`, written by `kiln_manage::report`), where the zip went,
and, for a signed-in post, the player's mention. Since 0.2.0-dev.32.2, a post sent without Discord mentions nobody.
The check step draws the same from the same report (`kiln_manage::community::post`): the
relay's versions line ("Kiln 0.2.0-dev.29.18 · Launcher 0.2.0-dev.29.18 · Arch Linux · GE-Proton10-3 · game build
26404966 · 12 mods on") and its tags (the kind's, then Windows, Linux, or Steam Deck and Linux).

## What the launcher keeps on this PC

| File (data folder) | What | Until |
|---|---|---|
| `community.json` | `{format: 1, shown, presence, presencePack, notify, relay?}` | the player changes it |
| keyring entry, or `community-session.json` (0600) | `{format: 1, relay: "<host>", session, account}` | sign out |
| `community-reports.json` (owner-only; Since 0.2.0-dev.32.2) | the newest 20 reports sent without Discord: their keys, posts and team replies, seen reply ids, notification choices and polling state | Delete my post, Remove from this list, or displaced by a newer report; signing out does not remove them |
| `community-known.json` | the last known-problems list (public) | replaced at the next page open |
| `community-tester.json` | a tester's results for the current test build `{build, steps: {id: {result, note}}}` | the next build, Stop testing, sign out |

The account and the posts as last read stay in memory while the launcher runs, so the page can say "as of 11:47" when
offline. The keyring is read once a run (again after a sign-in, a sign-out, or 5 minutes after it held no session), so
the status the page reads every minute never starts `secret-tool`. Nothing about the player's Discord account stays
after sign-out.

# The Kiln menu (players and server admins)

Since Kiln 0.2.0-dev.32.2 Kiln's menu is a full-screen page in the game's own look: the game's font, framed panels,
buttons and menu sounds, with the world blurred behind it like behind the game's own menus. Everything Kiln and your
mods offer in the game is in one place: your mods, their settings, their keys, the server you are on, and where mods
change the same thing.

Modders: how a mod shows here is in [modding/game-look-ui.md](modding/game-look-ui.md#your-mod-in-kilns-menu).

## Opening and closing it

- **Insert** opens and closes it (change the key on the **Keys** page; it is always a keyboard key or a mouse button).
- **Mods** in the game's main menu and in its pause menu opens it too; with a controller, use the pause menu's entry.
- **Esc** or **B** closes one thing per press: an open question, list or text being typed first, then the open page (a
  mod's settings back to the list), then the menu. With nothing open, the first press closes the menu, wherever the
  keyboard or controller focus is (since 0.2.0-dev.32.14; before, the first press only moved the focus to the section
  list on the left, and after using a controller it could take several presses or a mouse click).

The page has a header (Kiln and the world you are in), the sections on the left, the page in the middle, and a hint bar
at the bottom showing the keys or controller buttons you can press now, for the device you used last (its **Back** can be
clicked too). On an ultrawide screen the page stays a comfortable width in the middle and the world shows at the
sides.

## The sections

**Q** / **E** (keyboard) or **LB** / **RB** (controller) step through them; or click one.

### Mods

Every mod you have installed, of every framework Kiln runs (Kiln, ShroudForge, EML, XHL, EMF, native and the others),
each with its icon (or its framework's emblem), its name, its author and framework, its version and its state: **On**,
**Off**, **Error** or **Needs restart**. The launcher handles versions and updates, so there is no "Update" here.

- **Search** names, authors and frameworks as you type. The **X** in the box clears it. **Ctrl+F** or **Y** (Triangle)
  jumps to the box.
- **Filters**: the framework selector (All, Kiln, ShroudForge, EML, XHL, Other) and the state tabs (All, On, Off,
  Error, Needs restart) work together. The counter under the list ("12-19 of 46") says which rows you see.
- **The mod's page** on the right: its description, what is wrong and what to do about it (a missing requirement, an
  error), where it runs and its load order. Its ids and folder show on demand.
- **WHAT'S NEW** (since 0.2.0-dev.32.28), on a Kiln mod's page when its author wrote notes for its versions
  ([the manifest's `changelog`](modding/manifest.md#changelog)): the newest version's notes, a line **Show every version
  (5)** that lists them all (**Show only the newest** takes it back), and the switch **Show after updates**. Off, the
  main menu's "What's new" window leaves this mod out from now on (the notes stay here); it never changes what you have
  seen. Reading works wherever the Kiln menu opens, in a world too.
- **Its buttons**: the gold button is the mod's own action (the entry it adds to the game's menu, for example "Open
  altar ledger"); **Settings** opens its settings (**S**, or **X** / Square on a controller). A ShroudForge mod has its
  switch here.
- **EMF mods' switch** (since 0.2.0-dev.32.24): Kiln runs EMF mods itself, so EMF's own console and its Mods tab do not
  open. An EMF mod's gold button is **Enable mod** / **Disable mod** instead, and it applies at the next game start. It
  sets `enabled=1` / `enabled=0` in the mod's own file, `<configDir>/emf/<id>.ini`, which kiln-emf reads. Only that value
  changes; a missing line, section or file is added. Links, junctions and UTF-16 files are left as they are, and the
  pane says why. For UTF-16, use `emf.set <mod> enabled 0|1` instead. If another settings save holds the file for more
  than two seconds, the pane says "Not saved" and asks you to try again.
  - A mod switched off in the launcher's profile can't be turned on here (the profile's off wins). Its button shows
    dimmed, with "Switched off in the profile: turn it on in the Kiln launcher (Profiles)".
  - Mods that need it (EMF's Lua host `lua` and its scripts, or any mod others depend on): one line names the mods that
    are on and stop with it when it is off, for example "Mods that need it stop when it is off: Kill Counter,
    Shroudsurge".
- **Menu entries** (under the list) lists the entries mods added to the game menu you can open from where you are (the
  main menu or the pause menu), also the ones hidden there, and runs them.
- **Mods that did not start.** When any mod did not start, the first main menu of a start shows one notice: "Kiln: 3 mods
  did not start. See Mods in the Kiln menu, or the launcher's Play page." Open Mods here to see which ones are in
  **Error** (a mod that failed to start or whose folder is missing); the launcher's Play page names each with its reason.

**The "What's new" window** (since 0.2.0-dev.32.28). When a Kiln mod you have updates, and its author wrote notes for
the new version, the main menu shows them once, in one window for every mod that updated: each mod's icon, its name,
"1.1.0 → 1.4.0", and the new versions' notes newest first (at most ten versions a mod, then "and 4 older versions": the
rest are on its Mods page). Tick **Don't show this mod's updates again** under a mod to stop its updates there;
**Got it**, the **X**, **Escape** or a controller's back closes the window and counts the notes as read. It opens at
the main menu only, never in a world, and not while the Kiln menu or another window is open; if you leave the main menu
with it open (starting a world, say), it shuts unread and opens again the next time you are at the main menu. A mod you
have just installed shows nothing, and neither does the first start with a Kiln that has this window (it only records
each mod's version), so the first window comes with the first real update after that. Turn it off for every mod in
**Settings > Kiln** (**Mod changelogs**, or in `kiln/config/menus-client.json`: `modChangelogs`). What you have read is kept
in `kiln/state/mod-changelog.json`, one for the game and not per launcher profile.

### Settings

A list of what has settings: **Kiln** and **Graphics** first, then your mods. A mod marked **Modified** has a value
that is not its default; **Needs restart** has a saved value that only applies at the next launch. Search the list by
name.

Open one to change its settings:

- **Changes apply as you make them.** There is no Apply button. **Undo** takes back your last change there.
  **Reset to defaults** asks first (the safe choice, **Keep settings**, is focused) and can be undone too.
- **The side panel** explains the setting you point at or move to: what it does, its value and default, its range or
  choices, who can change it and when it takes effect. **# Show raw ID** shows the setting's name in the mod's file.
- **Sliders**: drag them, use left and right (LT / RT held: ten steps), or turn the mouse wheel over one after resting
  the pointer on it. Click the number to type an exact value.
- A **Needs restart** setting is saved at once and applies at the next launch; until then the side panel shows the value
  in use.
- **Server-locked**: on someone else's server, the server's own settings are read-only and show the server's values.
  When you host or play alone they are yours to change.
- Some mods add their own buttons under their settings (for example "Apply to lanterns").

**Settings > Kiln**:

| Setting | What it does |
|---|---|
| Look | the look of mods' windows: the game's own (default), the game's look translucent, Kiln's classic ember look, or a look a mod offers |
| Background opacity | how solid a translucent window is (with the translucent look) |
| Opacity | how opaque Kiln's windows are, text included |
| Size | the size of Kiln's UI on top of the game's own UI scale; applies when you let go of the slider |
| Text size | 80 %, 100 %, 120 % or 140 %: the text in Kiln's menu and windows; rows grow with it |
| Blur behind menus | **On**: the world behind Kiln's menu and windows is blurred and dimmed like behind the game's menus. **Dim only**: only darkened, no blur (less work for the graphics card). **Off**: nothing behind windows; the menu keeps a plain dark layer so its text stays readable |
| Interface sounds | the game's own menu sounds when you move between and change Kiln's controls |
| Reduced motion | panels open and notices show at once, without sliding or fading |
| Controller glyphs | the button symbols hints show for a controller: Automatic, Xbox, PlayStation or Nintendo Switch. Automatic shows Xbox buttons for now: with a PlayStation or Switch controller, pick yours |
| Language | Kiln's own texts: the game's language, or another |

Kiln's other settings follow under their own names, among them **Match game UI scale**: on (the default), Kiln's
windows and mods' windows in the game's look are as large as the game's own menus at any resolution and UI scale;
off, they are sized by your display's scaling as before 0.2.0-dev.32.2. Where the blur cannot run (an older Kiln part,
a graphics card too slow for it), **On** falls back to dimming. **Mod changelogs** ("What's new after mod updates", on by
default) lets the main menu show a mod's new notes once after it updates (see **The "What's new" window** above); off, it
never does, and each mod's notes stay on its Mods page.

**Settings > Graphics**: Kiln's frame cap, the DLSS preset and render size, the upscaler, and the readout
([graphics.md](graphics.md)).

### Keys

Every key binding of Kiln and your mods, grouped by owner (Kiln first, with the menu's own key), with a **Keyboard**
and a **Controller** column. The columns have a fixed layout: nothing to drag or adjust.

- **Change a key**: choose the cell and press the new key, mouse button or controller button (the column says which
  device it listens for). Hold LB, RB, LT or RT and press another button for a combination. **Esc** or **B** cancels.
- **Reset** one binding to its default, or all of an owner's (asked first); or **unbind** it.
- Actions that share a key are marked **Shared binding**, and the side panel lists them.
- The menu's own key is a keyboard key or a mouse button and cannot be unbound.

### Server

The world you are in: who hosts it and its name, Kiln's connection with it, the players (when you host), the round trip,
the mod sync (content and synced settings), and the server's warnings and mods. On the right, the **server windows**:
the windows the server offers you (pick one to open it), and two switches, **Server windows** (every server) and **On
this server**. A server can never open one by itself.

### Commands (in a world)

Since Kiln 0.2.0-dev.32.4, while you are in a world, **Commands** follows Server: the chat commands the server
lets you use, of Kiln and its mods (other loaders' commands are not listed), with how each is typed. The command browser
is by bisdat ([pull request 169](https://github.com/frostdev-ops/kiln/pull/169), idea #44).

- **Search** names, aliases, descriptions and mod names as you type (**Ctrl+F** or **Y** jumps to the box); the selector
  beside it shows all commands or one mod's, with their counts.
- **The command's page** on the right: what it does, its other names, each way to type it, and what each part means
  (a whole number from 1 to 1000, optional, its default; a choice shows its values).
- **Copy** copies a line as shown, with its placeholders. **Use** keeps the words before the first part you fill in
  (`/zone create `) and closes the menu: open the chat with an empty line within 30 seconds and it is typed there for
  you to finish. Kiln never sends a command, and a line you had already started is kept (nothing is typed then). Use
  needs **Chat completion** on (Kiln's settings in the launcher) and a server whose commands start with `/`.
- The list comes from the server when you open the page, filtered for you: only what you may use. **Refresh** asks again.
  A server without the list (an older Kiln, or no Kiln) says so: `/help` still works there.
- **A key for it**: Kiln's **Commands** binding on the **Keys** page opens the menu here. It has no key until you set one.

### Conflicts

Where two or more mods change the same record of the game's data: each record in words, the mods that change it in the
order they apply, and which value is in effect and why. **# Show raw ID** shows the record's own name.

### Your mods' own sections (Mods)

Since Kiln 0.2.0-dev.32.3 a mod can add up to two sections of its own (a ledger, a map of its places): they are listed
under a **Mods** caption between Conflicts and Developer, each with its mod's icon and a small number when something waits
for you there. They work like Kiln's own: **Q** / **E** or **LB** / **RB** step through them, **Esc** or **B** goes back.
The caption is only there while a mod you run has a section. When there are more sections than fit, the list on the left
scrolls (mouse wheel, or the controller's focus).

### Tools (Developer)

For troubleshooting: **Log** (kiln.log's last lines, following new ones), **Hooks** (what Kiln and mods hook) and
**Status** (the overlay, Kiln's windows, the network's counters and the developer windows), and a test notice.

## With a controller

- **D-pad** or **left stick**: move between controls. **A**: choose. **B**: back.
- **Right stick**: scroll the list or page.
- **LB** / **RB**: previous and next section. **Y** (Triangle): search. **X** (Square): a mod's settings, or clear a
  search.
- **Typing**: a letter board opens for searches and short texts. **X** deletes, **Y** types a space, **LT** switches
  capitals, **Start** (Options) confirms, **B** cancels.
- The hints show Xbox buttons until you pick your controller in **Settings > Kiln > Controller glyphs** (PlayStation,
  Nintendo Switch).

## Notices and HUD lines

In the game's look, the notices mods and Kiln show (toasts) stack at the left of the screen, clear of the quest list,
the minimap and the hotbar, each with an icon, its kind ("Information", "Warning", ...) and its message. A server's
notice shows at the top centre, under the compass. Mods' HUD lines sit in small boxes placed clear of the game's own HUD.
With **Reduced motion** they appear at once.

## Older pieces

If a part of Kiln's in-game UI is older than the rest (a hand-copied kiln-ui.dll), you get the menu of 0.2.0-dev.32.1,
or its pages inside the new menu's sections. Reinstall Kiln from the launcher to get everything.

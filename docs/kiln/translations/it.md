# Italian (it): notes for reviewers

Kiln's Italian texts (Italiano) came in 0.2.0-dev.29.19 as a **machine translation** (made with Claude, an AI model),
waiting for native speakers to check and improve them: [the review issue](https://github.com/frostdev-ops/kiln/issues/97). The files are
[`launcher/src/i18n/it.json`](../../../launcher/src/i18n/it.json) (the Kiln Launcher) and
[`runtime/locales/it.json`](../../../runtime/locales/it.json) (Kiln's texts in the game);
[translating.md](../translating.md) has the format and how to test a change without building anything.

Below: the choices the translation made, its glossary, and what a native speaker should look at first.

**Game terms follow Enshrouded's own Italian texts.** On 2026-12-06 the game terms were checked against the game's
it-IT loca table (read from an installed client's `enshrouded.kfc`, the same texts Kiln reads at runtime): the
"(game)" rows below are the game's wording; change them only if the game changes them.

Files: `launcher/src/i18n/it.json` (7,321 texts) and `runtime/locales/it.json` (1,469 texts), every English text.
These file totals count each plural form separately.
`language.name`: "Italiano". Supplied plural forms: `one`, `other`. Italian's CLDR `many` (whole millions in the
launcher) uses the same wording as `other`, which Kiln uses as the fallback; decimals also use `other`.

## Address form
Informal "tu" everywhere (imperatives: "Chiudi il gioco", "Accedi", "Scegli"), as Italian games and launchers do.
Buttons use the imperative ("Salva", "Aggiorna"); status lines use past participles ("Salvato", "Rimossa").

## Glossary (English -> Italian)
| English | Italian | Note |
|---|---|---|
| mod | mod (feminine: la mod, le mod) | common Italian gaming usage; check gender |
| profile | profilo | |
| runtime | runtime (m.) | |
| loader | loader (m.) | |
| engine (other loaders) | motore | |
| plugin | plugin | |
| launcher | launcher (m.) | |
| Library | Libreria | |
| modpack | modpack (m.) | |
| server / client | server / client | |
| world | mondo | |
| save / save file | salvataggio / file di salvataggio | |
| backup | backup | "Backup ora", "fare il backup" |
| test build | build di prova (f.) | |
| release | release (f.) | |
| beta | beta | |
| channel | canale | |
| support report (zip) | report di supporto | |
| report (an engine's / crash report) | rapporto | kept distinct from the support "report" |
| switch on / off (a mod) | accendere / spegnere; accesa / spenta | matches the flame metaphor ("Lit" = Accesa, "Put out" = Spenta) |
| enable / disable (a setting) | attivare / disattivare; attivo / spento | |
| install / uninstall | installare / disinstallare | |
| roll back | tornare indietro / tornare a {version} | |
| cook (build mod assets) | compilare; "Cook again" = Ricompila | reviewer: maybe a better word |
| safe idle | modalità sicura | |
| step aside | farsi da parte / lasciare il posto | "si è fatto da parte", never "messo da parte" |
| drop-in folder | cartella drop-in | |
| hook | hook / agganciare | |
| load order | ordine di caricamento | |
| config | config (f.) | |
| frame cap | limite fotogrammi | |
| readout (graphics) | indicatore | |
| upscaler | upscaler | |
| render scale | scala di rendering | |
| DLSS modes | Prestazioni, Bilanciato, Qualità, Prestazioni ultra, Qualità ultra | (game's graphics menu) |
| frame generation | generazione di fotogrammi | |
| the Flame | la Fiamma | |
| Flame level | livello della Fiamma | |
| Flame Altar | Altare della Fiamma | (game) |
| the Shroud | il Manto | (game): "Tempo nel Manto", "Radici del Manto", "Zone del Manto" |
| Survivor(s) | Superstite / Superstiti | (game) |
| crafting station | postazione (di creazione) | (game): "postazioni di creazione" |
| workshop (world setting) | bottega | (game): "Velocità produzione bottega" |
| chest | cassa | (game): "Cassa di legno", "Cassa d'argento" |
| XP | PE (punti esperienza) | (game): "PE combattimento" |
| buff(s) | potenziamento / potenziamenti | (game): "Buffs" = "Potenziamenti", loca id `1936666757`; data-pack section label |
| perk(s) | vantaggio / vantaggi | (game): "Inspect Perks" = "Ispeziona vantaggi", loca id `1348375080`; data-pack section label; internal collection ids `buffs` / `perks` stay unchanged |
| durability | solidità | (game) |
| item durability (world setting) | Solidità dell'equipaggiamento | (game), loca id `3740849514` |
| perk recycling refund (world setting) | Resa riciclo potenziamento equipaggiamento | (game), loca id `2185928` |
| body heat | temperatura corporea | (game) |
| grappling hook | rampino | (game) |
| Elixir Well | Pozzo di Elisir | (game) |
| Gem Forge | Forgia delle gemme | (game) |
| attributes | Costituzione, Spirito, Tempra, Forza, Destrezza, Intelligenza | (game); Endurance = Tempra |
| skill-tree classes | Superstite, Maestro delle bestie, Ranger, Assassino, Ingannatore, Stregone, Guaritore, Mago da battaglia, Tank, Guerriero, Barbaro, Atleta | (game, see Please check) |
| item categories | Attrezzi (tools), Strumenti (instruments), Progetti, Consumabili, Collezionabili, Valuta | (game) |
| workbench | banco da lavoro | |
| tombstone | lapide | |
| grave | tomba | |
| glider | aliante | (game); gliding = planata |
| backpack | zaino | |
| stamina | vigore | (game) |
| rarity: Common ... Legendary | Comune, Non comune, Raro, Epico, Leggendario | |
| NPC | PNG | |
| waypoint | waypoint | |
| respec | redistribuire (punti) | |
| endorsements (Nexus) | apprezzamenti | |
| Rich Presence | Rich Presence | |
| Power (Steam Deck menu) | On/Off | Steam `steamui/localization/steamui_italian-json.js`: `Power` |
| Add a Non-Steam Game to My Library | Aggiungi un gioco non di Steam alla Libreria... | Steam `public/steamui_italian.txt`: `Steam_menu_AddShortcut` |
| Add Selected Programs | Aggiungi i programmi scelti | Steam `public/steamui_italian.txt`: `steam_addshortcuts_AddSelectedPrograms` |
| team (admin, PvP) | squadra; leader = capo | "Squadre e PvP", "/team" commands keep their English names |
| friendly fire | fuoco amico | |
| safe zone / PvP zone | zona sicura / zona PvP | |
| raid (admin) | incursione | |
| spawner | generatore | (game): "Spawner" = "Generatore"; respawn = rigenerazione |
| place (a saved, named spot) | luogo | |
| summon | evocare; "Summon" = Evoca | |
| lock / locked (base objects) | lucchetto; chiudere a chiave / chiuso a chiave | |
| unlock / unlocked (base objects) | sbloccare / sbloccato | "Sblocca" removes the lock; it does not open the object |
| stranger (not an owner) | estraneo | |
| box (zone shape) | parallelepipedo | sphere = sfera |
| powers (admin): God mode | poteri; Invulnerabile / Invulnerabilità | |
| level cap | livello massimo | |
| combat tally | conteggio scontri | |
| web panel | pannello web | |
| step (server simulation) | step (m.) | "Step/s", "Step p99", "ogni pochi step"; not physical "passi"; map size increments still use "passi" or "decimi di metro" |
| uptime | Attivo da | |
| data pack | data pack (m.) | |
| key bindings (in game) | Assegnazioni comandi | (game) "Keybindings" |
| unbound | Non assegnato | (game) "Unassigned" |
| D-pad / stick | croce (direzionale) / levetta | (game) "stick" = levetta |
| the Gate (Kiln's registry) | il Gate | |
| hold (live value) | blocco; "held by" = bloccato da | as in the launcher's registry page |
| conflict / overlap | conflitto / sovrapposizione | |
| hosting (your world) | Stai ospitando; host | |
| mod sync | sincronia mod | short label |
| toast (notice) | notifica | |
| (launcher) drawing / renderer | disegno / renderer | "Questo avvio disegna senza GPU" |
| developer tools | strumenti per sviluppatori | |

The Steam labels above and "Opzioni di avvio" (Launch Options) were checked against the installed client's Italian
UI resources on 2026-12-06; they quote Steam's wording rather than translating the English labels literally.

## Please check (native speaker)
- **Skill-tree class labels**: the game's texts have two words for some classes (Wizard: "Stregone" / "Stregoneria", Healer: "Guaritore" / "Guarigione", Barbarian: "Barbaro" / "Barbarie"). The editor uses the person form like the other classes; if the game's skill tree shows the other form, use that.
- **Mod gender**: I used feminine (la mod / le mod, "accesa", "rimossa"). If you prefer masculine, many adjectives and participles need changing.
- **Server settings names** (`admin.gameSettings.*`): the reviewed labels use the game's wording ("Tempo prima dell'inedia", "Effetti spavento durante l'addomesticamento", "Attacchi nemici simultanei", "Calmare i nemici", "Costo potenziamento arma", "Solidità dell'equipaggiamento", "Resa riciclo potenziamento equipaggiamento"). No game label was found for "Bonus minaccia" (threat bonus) and "Forza della maledizione" (curse strength): check them in the game's world settings.
- **"Cook" = compilare**: Kiln "cooks" mod models, animations and sounds for the game. "Compilare" is technical; "preparare" or keeping "cook" are options.
- **"Lit / Out" flame wording** (servers Mods page, mod lists): rendered as Accesa / Spenta, so the flame image is weaker than in English.
- `servers.list.namePlaceholder` "Ember Isles" became "Isole di Brace" (a sample server name).
- `checks.verdict` PASS / FAIL as "OK" / "KO" (short, common in Italian test talk).
- English `servers.head.stoppedKiln` / `stopped` look cut ("Start runs it ."): translated as written, without the stray space.
- Two texts were reworded only to pass the link check (the checker reads "file:" as a URL scheme): `settings.upscalers.gameRunning`, `community.send.check.zipHint`, and in game `catalog.file.unreadable`, `shroudforge.files_unreadable`. Avoid writing "file:" in future edits.
- **New on 2026-12-06 (machine drafts; reviewed against English and game texts, not yet by a native speaker)**: the admin pages for teams and PvP, bases and locks, raids,
  spawners and places (`admin.teams.*`, `admin.bases.*`, `admin.raids.*`, `admin.spawners.*`, zone shapes), the
  servers overview, list, activity and wizard, the settings sections and search, and in game the settings, tools,
  server, mods, keys and conflicts pages. Look first at: "incursione" for raid, "generatore" / "luogo" for spawner /
  place, "parallelepipedo" for a box zone (long; keep its three-dimensional meaning if shortened), "Invulnerabile" for the God power,
  "Conteggio scontri" for the combat tally (`kwDeck.tally.*`, K/D as "U/M"), "Sincronia mod" for mod sync,
  "Croce su/giù/sinistra/destra" for the D-pad, `keyspage.pad.back` "Visualizza" (the Xbox View button),
  `settings.render.force*` (long technical texts about WebKit on NVIDIA), and `shell.foreignClash.placeArea`, which
  quotes the area name in «» so every area word fits one sentence.

## Not translated yet
None on 2026-12-06: the texts English had gained since this translation (1,173 launcher texts, mostly the newer admin
pages: bases, teams, raids, spawners, the servers overview and activity; 455 in game, mostly the settings, tools,
server, mods, keys and conflicts pages; a plural group counted as one) were filled the same day with machine drafts
that follow this glossary. Texts added to English later show in English until someone adds them;
`bun scripts/i18n-check.ts` reports the launcher's total.

Kept in English on purpose (the same in Italian, or a name): Kiln, Steam, Steam Deck, Nexus Mods, ShroudForge, Pack
Studio, Crucible, Discord, Rich Presence, PvP, Mana, Ranger, Tank, Online, Log, Console, Backup, Server, Mod, Modpack,
Plugin, Loader, Runtime, Release, Beta, Vanilla, Template, Live, Community, Home, Desktop, Overlay, Config, Upscaler,
units (m, km, ms, s, KB, MB), placeholder-only and number formats, and developer column heads (p50, p99, RTT, GUID).

## Labels longer than English (could not keep short)
Italian runs longer; most are under ~130%, these are clearly over and worth a look in the UI:
- `deck.kiln.holdUninstall` "Tieni premuto per disinstallare", `community.deck.holdDelete` "Tieni premuto per eliminare il post"
- `admin.players.respecTree` "Redistribuisci l'albero delle abilità", `admin.players.respec` "Redistribuisci"
- `admin.zones.action.loot` "Saccheggiare e raccogliere", `admin.gameSettings.tamingStartleRepercussion` (the game's own label, "Effetti spavento durante l'addomesticamento")
- `mods.order.onClient` / `onServer` "Ordine di caricamento su un client/server", `profiles.chain.orderNotChanged`
- `shell.serverNav.combat` / `admin.pages.combat` "Combattimento"
- `settings.graphics.labels.dlssScale` "Dimensione di rendering DLSS"
- `shell.drop.dropsUnavailable` / `ui.dropZone.dropsUnavailable` "Trascinamento file non disponibile"
- In game: `mods.details.load_order` "ORDINE DI CARICAMENTO", `checks.key.pass` "Segna come superato il controllo in corso"
- Deck tab `deck.app.tabs.settings` shortened to "Impostaz." and `addMods` to "Aggiungi" to fit.

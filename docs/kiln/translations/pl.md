# Polish (pl): notes for reviewers

Kiln's Polish texts (Polski) came in 0.2.0-dev.29.19 as a **machine translation** (made with Claude, an AI model),
waiting for native speakers to check and improve them: [the review issue](https://github.com/frostdev-ops/kiln/issues/96). The files are
[`launcher/src/i18n/pl.json`](../../../launcher/src/i18n/pl.json) (the Kiln Launcher) and
[`runtime/locales/pl.json`](../../../runtime/locales/pl.json) (Kiln's texts in the game);
[translating.md](../translating.md) has the format and how to test a change without building anything.

Below: the choices the translation made, its glossary, and what a native speaker should look at first.

**Game terms follow Enshrouded's own Polish texts.** On 2026-12-06 the game terms were checked against the game's
pl-PL text table (read from an installed client's `enshrouded.kfc`, the same texts Kiln reads at runtime): the
"(game)" rows below are the game's wording; change them only if the game changes them.

As of this review, `launcher/src/i18n/pl.json` contains 6461 text values and `runtime/locales/pl.json` contains 1022 text values
(including additional Polish plural forms). Structural checks pass, but the launcher has 1173 of 7122 source texts
untranslated and the runtime has 455 of 1447 source texts untranslated (plural groups counted once). Those texts fall back
to English; this lane does not add keys. Machine translation by an AI agent: please read it as a native speaker would.

## Address form
- Informal "ty", lower case in the middle of a sentence ("twoje mody", "Zamknij grę"), as Polish games and launchers do.
- Buttons are imperatives ("Zainstaluj", "Usuń", "Wczytaj"); tabs and column heads are nouns ("Zapisy", "Kopie zapasowe").
- Status lines use impersonal past forms to avoid gender ("Usunięto", "Zapisano", "Włączono {count} modów").
- Some first and second person past forms are masculine: "Zweryfikowałem pliki gry", "Dołączyłem", "Nie mogłem
  wypróbować", "Tylko to, co znalazłem", "Anulowałeś", "Umieściłeś", "wybrałeś", "Co robiłeś?". Please say if a neutral
  wording reads better. Names of other people use "odpowiedział(a)" / "przeczytał(a)".

## Plurals
- Polish CLDR uses `one` for 1; `few` for integers ending in 2–4 except 12–14; `many` for other integers; and `other`
  for fractions. Counted nouns normally have all four forms. Some count-neutral groups instead use an `other` fallback;
  for example, `buildFeatures.otherSideCount` has "Liczba funkcji: {count}" outside the singular.
- `other` is not always the same as `many`: `crucible.preview.downloadSome` uses "{count} moda" for fractions and
  "{count} modów" for `many`. Most counts in the UI are whole numbers; the existing fraction forms still need a native read.
- Where English counts without a plural object ("{count} skipped", "{n} found"), Polish uses "Label: {count}" to avoid
  wrong case endings ("Pominięto ({count}): ...", "Znaleziono: {n}"). The `{sent}` counts in `community.send.err.rateAnon`
  and `rateAnonDay` also use "Liczba raportów ...: {sent}", since those keys are not plural groups.

## Glossary (English -> Polish)
| English | Polish |
|---|---|
| mod / mods | mod / mody (gen. pl. modów) |
| profile | profil |
| runtime (Kiln's files in the game; the Runtime page) | środowisko; page "Środowisko" |
| runtime bundle | pakiet środowiska |
| loader | loader (pl. loadery) |
| engine (SF, EMF... inside Kiln) | silnik |
| engine plugin | wtyczka silnika |
| native mod / plugin | mod natywny / wtyczka |
| report / support report | raport / raport dla wsparcia |
| Kiln support | wsparcie Kiln |
| modpack | modpack |
| launcher | launcher |
| server / dedicated server | serwer / serwer dedykowany |
| world | świat |
| test build / release / beta | wersja testowa / wydanie / beta |
| channel | kanał |
| game build | wersja gry |
| update | aktualizacja / Aktualizuj |
| roll back | Przywróć poprzednią / Wróć do {version} |
| save (game file) / Saves | zapis / Zapisy |
| backup | kopia zapasowa (short: kopia) |
| library | biblioteka |
| data folder / game folder | folder danych / folder gry |
| switch on / off | włącz / wyłącz; short "Wł." / "Wył." |
| lit / put out (flame metaphor, server mods) | zapalony / zgaszony |
| safe idle | tryb bezpieczny |
| vanilla | czysta gra; "Play vanilla" = "Graj bez Kiln" |
| boot (Kiln boot) | rozruch |
| cook (making a mod's models, sounds from the game) | przygotować / przygotowanie |
| hook | hook (pl. hooki), "hookuje" |
| step aside (a loader yields to another) | ustąpić |
| crash / crash report | awaria / raport awarii |
| overlay / toast | nakładka / powiadomienie |
| keys, binding | klawisze, przypisanie |
| upscaler | skalowanie (metoda skalowania); never "odblokuj" |
| frame generation / frame cap / readout | generowanie klatek / limit klatek / odczyt |
| sign in / out | zaloguj się / wyloguj się |
| permissions, node, rule | uprawnienia, węzeł, reguła |
| waypoint | punkt trasy (game) |
| spawn (admin action) | przywołać / przywoływanie |
| creature / enemy / item | stwór / wróg / przedmiot |
| loot / drop table | łup / tabela łupów |
| crafting / crafting station | wytwarzanie / stanowisko rzemieślnicze (game) |
| workshop (world setting) | warsztat (game): "Prędkość produkcji warsztatu" |
| recipe | receptura (game) |
| equipment (worn gear) / inventory | wyposażenie / ekwipunek (game: "Ekwipunek" is the inventory screen) |
| consumables | jednorazowe (shortened from the game's "Przedmioty jednorazowego użytku", loca ID 1601110851) |
| blueprints | schematy (game) |
| durability | trwałość (game) |
| grappling hook | hak z liną (game) |
| Flame Altar | Ołtarz Płomienia (game) |
| creative mode | tryb kreatywny |
| guided checks | testy z przewodnikiem |
| talent tree, respec | drzewko talentów, reset (umiejętności) |
| XP | PD (punkty doświadczenia) (game) |
| Gem Forge | Kuźnia klejnotów (game) |
| the Flame / Flame level | Płomień / poziom Płomienia |
| required Flame level for Shroud removal (world setting) | Wymagany poziom Płomienia do zniszczenia Mgły (game, loca ID 2581364027) |
| the Shroud | Mgła, capitalised (game): "Czas we Mgle", "korzeń Mgły", "Strefy Mgły" |
| Survivors (roster) | ocalali ("lista ocalałych") (game) |
| tombstone / grave | nagrobek / grób |
| glider | lotnia (game); the world setting is the game's "Turbulencje szybowca" |
| rarity: common ... legendary | powszechny, niespotykany, rzadki, epicki, legendarny (game) |
| attributes (save editor) | Siła, Zręczność, Inteligencja, Krzepa (Constitution), Kondycja (Endurance), Dusza (Spirit) (game) |
| skill-tree classes | Ocalały, Władca bestii, Obieżyświat (Ranger), Skrytobójca, Manipulant (Trickster), Czarodziej, Uzdrowiciel, Mag bitewny, Twardziel (Tank: the game's English says Guardian), Wojownik, Barbarzyńca, Mięśniak (Athlete) (game) |
| endorsements (Nexus) | polecenia ("Najczęściej polecane") |
| confirm words | wyczyść, usuń, zapomnij, przywróć, przełącz, odinstaluj |

## Please check
1. **Game terms** now follow Enshrouded's Polish texts (see the "(game)" rows): Mgła, ocalali, rarity names,
   attributes, skill-tree classes, and the world settings in `admin.gameSettings` where the game has a label for them.
   Settings with no game label kept Kiln's wording: "Pogoda", "Osłabienie z głodu" (the game's closest is "Tryb śmierci
   głodowej"), "Zdobywane surowce", "Premia zagrożenia", "Siła klątwy", and the tombstone options. Is "Tier" (save editor
   item filter) better as a Polish word?
2. **DLSS modes**: the game table confirms Jakość (loca ID 1442456054), Wydajność (952609214), Ultrawydajność
   (318966959) and Ultrajakość (3956544914). Kiln uses Zrównoważony for Balanced; the table also has "Balance" →
   "Równowaga" (1905947454), but its menu context was not verified. Please check the Balanced label in the actual game menu
   before changing it (`graphics.mode.*` in game, DLSS labels in launcher settings).
3. **"Runtime" = "Środowisko"**: a short Polish word for the page; some Polish modders may prefer "Runtime".
4. **"Cook" = "przygotować"**: neutral; the furnace pun of Kiln ("wypalić") was not used. Check it reads clearly.
5. **Confirm words keep Polish letters** (usuń, wyczyść, przywróć, przełącz): typed exactly. If ASCII words are wanted
   (e.g. "skasuj", "odzyskaj"), change them.
6. **Steam's Polish labels** in Deck help and launch-option hints: Biblioteka, Właściwości, Ogólne, Opcje uruchamiania,
   Zasilanie, Przełącz na pulpit, Dodaj grę spoza Steam do mojej biblioteki…, Dodaj wybrane programy, Spoza Steam,
   "Sprawdź spójność plików gry". Checked read-only against the installed client's `steamui/localization/steamui_polish-json.js`
   on 2026-12-06 (`Menu_AddNonSteam`, `AddNonSteam_AddSelected`, `SwitchToDesktop`, `LibraryTab_NonSteam`,
   `AppProperties_LocalFilesVerify_game`); the legacy `public/steamui_polish.txt` agrees on the changed labels.
7. **Compass letters** on the admin map stay N, NE, E... (Polish "Pn-Wsch" was too wide for the map); "W" there means west.
8. Polish quotes „…” are used where English has “…”; straight quotes where English has straight ones.
9. Kiln terms kept as English loanwords: loader, hook, modpack, launcher, tick, proxy, preset, Rich Presence.

## Labels longer than about 130% of English
Most are common Polish phrases with no shorter natural form: "Uruchom ponownie" (Restart), "Kopie zapasowe" (Backups),
"Konfiguracje" (Configs), "Przywoływanie" (Spawn), "Punkt trasy" (Waypoint), "Przygotuj ponownie" (Cook again),
"Najczęściej polecane" (Most endorsed), "Aktualizuj" (Update), "Testy z przewodnikiem" (Guided checks), "Tryb kreatywny"
(Creative; the in-game HUD line uses "Kreatywny"), "Usuń przypisanie" (Unbind), "Statystyki ticków" (Tick stats),
"O programie" (About). Worth a look on the Deck and in the in-game Mods page if any of these get cut.

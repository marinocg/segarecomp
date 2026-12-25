# ADR 0404 · The launcher tells the player what is new, and a mod that is added is on

- Status: accepted
- Date: 2026-12-25
- Amends: ADR 0332 and 0348 (when the catalog is requested, what a catalog document may hold), 0351 (catalog formats), 0352 (the Add game review), 0266 (installing never selects)

## Context

The launcher could do much that players did not find. The official mods had no entry of their own, and their list showed package names, capability names and digests. A game in another
version than the one a mod is made for looked like a broken mod. A new release or a new mod was never mentioned: ADR 0332 and 0348 keep network use to what the player asks for. A mod had to be
installed, then selected, then prepared, and a dropped package did nothing useful outside the game's own tab. A Saturn game opened a bare file chooser for its BIOS.

## Decision

1. **Two checks a day at most, on by default, each with its own switch.** The launcher asks GitHub for the number of the latest release, and refreshes the official mod list. Off means no request.
   Nothing about the player, the games or the computer is sent, and nothing is downloaded, installed or started by a check. A failed check waits for the next day as well.
2. **A newer release is a notice with a link.** The address is built from the validated version number, never taken from the answer. A closed notice stays closed until the next
   release. A build whose version cannot be compared says nothing.
3. **New mods are counted beside Mods in the sidebar**, only those for games in the library, until the page is opened. The first list is the baseline: what was already there is not news.
4. **Mods is a destination of its own**: mods for your games, all, and installed, one card each, with a picture and one sentence. A mod for another version of a game you have
   says so. A mod's page names the exact file it needs, by its No-Intro name and SHA-256, and can check a file you choose. The check is local.
5. **A mod that is added is turned on.** The approval of executable code is unchanged: it is still for that exact package, on a sheet that says what the code may do. The second click added no
   safety, since a mod does not run before it is built. The original game stays installed, and one click turns it back on. Nothing is built without being asked for.
6. **A `.segapatch` can be dropped anywhere.** It is matched to the library by the images it names. It goes through the same checks and the same sheet as a chosen file. When no game
   matches, the launcher says which file is needed.
7. **Catalog format 4** (`catalog/index-4.json`) adds an optional `presentation` to an entry: a title, a sentence, the group and choice that make variants of one mod one card, the No-Intro
   names of its images, and one screenshot. It is read leniently: an entry this release cannot read is left out, and an unknown field is ignored. Before, one new field made the whole
   list unusable for every older launcher. The facts that decide what may be installed are read as strictly as before.
8. **A screenshot comes from the catalog's own folder only**, over HTTPS, with a stated size of at most 512 KiB and a stated SHA-256. The Mods page fetches the ones it does not have yet; each is checked before it is
   decoded, and kept.
9. **Format 3 is the fallback only when the server says there is no format 4** (404 or 410). Any other failure keeps the saved copy.
10. **The Saturn BIOS has a sheet**, with a place to drop the file, the versions the game accepts, and what was wrong with a refused file. The Add game review asks already.

## Consequences

- A launcher that is left alone makes up to two small requests a day. Automated runs (a script, a screenshot, autoplay) make none unless a test asks for it.
- What was seen is in `<library>/news.json`, which moves with the data location. Losing it costs one repeated notice.
- The catalog keeps formats 2 and 3 for older releases. They carry no presentation.
- The words changed with this: *Install*, *Installed*, *Turn on* and *Update* instead of *Prepare*, *Prepared*, *Use this mod* and *Prepare again*. The codes of status, mods and failures did not.

## Evidence

`launcher_news_gui_test` (the daily checks, the switch, the notices, the page, pictures, a newer list, the fallback), `launcher_catalog_test` (format 4, pictures, the fallback), `launcher_ui_support_test`
(versions, `news.json`), `launcher_patch_gui_test` and `launcher_sega_cd_mods_gui_test` (dropping, turning on), `launcher_saturn_gui_test` (the BIOS sheet). They run against doubles of the
servers. The windows were looked at on Linux with a software renderer.

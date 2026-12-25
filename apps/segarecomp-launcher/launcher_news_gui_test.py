#!/usr/bin/env python3
"""ADR 0404: what the launcher says by itself, and the Mods page, through the real launcher window (SDL dummy video, software renderer). Synthetic identities only.

SEGARECOMP_CATALOG_FIXTURE replaces the transport (see launcher_catalog_gui_test.py): every request is in the folder's requests.log. SEGARECOMP_NEWS_CHECK=1 lets a scripted
run make the daily checks a player's run makes by itself.
  version    one request a day at most; a newer release is a notice that can be dismissed until the next one; the switch off means no request and no notice; nothing is downloaded
  mods       the first list is a baseline; a mod that appears later for a game in the library is counted beside Mods until the page was opened
  page       titles, pictures, tabs, one card per group, hidden examples and replaced versions, "you have a different version", which file a mod needs
  format 3   the catalog's address answers "not found": the older document is read instead

usage: launcher_news_gui_test.py <Segarecomp> <fake_segarecomp> <fake_game> <segarecomp-cli> <source root>
"""
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

from launcher_catalog_gui_test import INDEX, MAPS, REPOSITORY, URL, entry_for
from launcher_mods_gui_test import MODS, OPEN, Profile, Runner, expect, press, sha, synthetic_rom

RELEASE = "https://api.github.com/repos/marinocg/segarecomp/releases/latest"
SCREENSHOTS = URL.rsplit("/", 1)[0] + "/screenshots/"
PNG = bytes.fromhex("89504e470d0a1a0a0000000d4948445200000001000000010802000000907753de0000000c49444154789c63606060000000040001f61738550000000049454e44ae426082")


def main():
    exe, fake_cli, fake_game, real_cli, root = sys.argv[1:6]
    fixtures = pathlib.Path(root) / "tests/fixtures/mod_scenery"
    r = Runner()
    with tempfile.TemporaryDirectory() as d:
        tmp = pathlib.Path(d)
        server = tmp / "server"
        server.mkdir()
        log = server / "requests.log"

        def requests():
            return log.read_text().splitlines() if log.exists() else []

        def profile(name):
            p = Profile(tmp, name, exe, fake_cli, fake_game, synthetic_rom(1), "game0.md")
            p.env.update(SEGARECOMP_CATALOG_FIXTURE=str(server), SEGARECOMP_NEWS_CHECK="1")
            return p

        def pack(name, image):
            project = tmp / name
            (project / "src").mkdir(parents=True)
            shutil.copy(fixtures / "provider.c", project / "src/provider.c")
            (project / "mod.toml").write_text((fixtures / "mod.toml").read_text().replace("@@SHA@@", sha(image)).replace("scenery-fixture-native", name))
            out = server / (name + ".segapatch")
            done = subprocess.run([real_cli, "mod", "pack", str(project), "--out", str(out)], text=True, capture_output=True, timeout=300)
            assert done.returncode == 0, done.stdout + done.stderr
            return out

        def shown(entry, title, **more):
            presentation = {"title": title, "summary": "One line for the player.", "images": [{"sha256": i["sha256"], "name": "World", "size": 16384} for i in entry["images"]]}
            presentation.update(more)
            return dict(entry, presentation=presentation)

        def serve(entries, fmt=4, name=INDEX):
            (server / name).write_text(json.dumps({"catalog_format": fmt, "packages": entries}))

        def release(tag, **more):
            (server / "latest").write_text(json.dumps(dict({"tag_name": tag, "draft": False, "prerelease": False, "html_url": "https://example.invalid/ignored"}, **more)))

        def run(p, name, script, extra=None):
            script = script + ["quit"]
            before = len(requests())
            trace = p.run(script, extra)
            r.check(name, script, trace)
            return trace, requests()[before:]

        first = entry_for(pack("news-first", synthetic_rom(1)), "MODSTEST")
        second = entry_for(pack("news-second", synthetic_rom(1)), "MODSTEST")
        foreign = entry_for(pack("news-foreign", synthetic_rom(2)), "MODSTEST")
        picture = {"url": SCREENSHOTS + "news-first.png", "sha256": sha(PNG), "size": len(PNG)}
        (server / "news-first.png").write_bytes(PNG)
        serve([shown(first, "First mod", screenshot=picture), shown(foreign, "Other version")])
        WAIT = ["frames 20", "catalog_wait", "frames 20"]

        # 1. the daily look: one request for the version and one for the list, then none for a day
        p = profile("daily")
        release("v99.0.0")
        trace, made = run(p, "first day", WAIT + expect(version_notice="99.0.0", mod_news=0, page="library"))
        r.expect(sorted(made) == sorted([RELEASE, URL]), f"one request each: {made}")
        r.expect("news=version 99.0.0" in trace and "catalog=daily_refresh" in trace, f"both checks ran by themselves: {trace!r}")
        trace, made = run(p, "same day", WAIT + expect(version_notice="99.0.0"))
        r.expect(made == [], f"nothing is asked twice a day: {made}")
        # a scripted or unattended run without the switch makes none of these requests
        quiet = profile("quiet")
        quiet.env.pop("SEGARECOMP_NEWS_CHECK")
        _, made = run(quiet, "scripted run", WAIT + expect(version_notice="-"))
        r.expect(made == [], f"a scripted run looks for nothing: {made}")

        # 2. a day later: the new mod is counted beside Mods until the page was opened; the closed notice stays closed for this version only
        news = p.lib / "news.json"
        state = json.loads(news.read_text())
        r.expect(state["mods_known"] and len(state["seen"]) == 2, f"the first list is the baseline: {state}")

        def next_day():
            old = json.loads(news.read_text())
            old["version_checked"] = old["mods_checked"] = int(time.time()) - 90000
            news.write_text(json.dumps(old))

        serve([shown(first, "First mod", screenshot=picture), shown(second, "Second mod"), shown(foreign, "Other version")])
        state["dismissed"] = "99.0.0"
        news.write_text(json.dumps(state))
        next_day()
        trace, made = run(p, "next day", WAIT + expect(version_notice="-", mod_news=1) + ["catalog_open", "frames 10", "page library", "frames 6"] + expect(mod_news=0))
        r.expect("news=mods 1" in trace, f"the new mod is announced: {trace!r}")
        next_day()
        release("v99.1.0")
        run(p, "a newer release", WAIT + expect(version_notice="99.1.0", mod_news=0))

        # 3. the switch: stored, no request and no notice; "Check now" still asks when the player does
        run(p, "switch off", ["update_check 0", "frames 4"])
        next_day()
        trace, made = run(p, "off", WAIT + expect(version_notice="-"))
        r.expect(RELEASE not in made and '"update_check_disabled": true' in (p.lib / "launcher-settings.json").read_text(), f"off is stored and asks nothing: {made}")
        _, made = run(p, "off, asked by the player", ["frames 6", "update_check now", "frames 30"] + expect(version_notice="-"))
        r.expect(made == [RELEASE], f"the player's own check is one request: {made}")
        # what is not a plain published release is never announced
        for name, tag, more in (("draft", "v100.0.0", {"draft": True}), ("prerelease", "v100.0.0", {"prerelease": True}), ("odd tag", "v100.0.0; open x", {}), ("older", "v0.0.1", {})):
            release(tag, **more)
            run(profile("rel" + name.replace(" ", "")), name, WAIT + expect(version_notice="-"))

        # 4. the page: cards by player's games, all, installed; a group is one card; examples and replaced versions are not listed
        wide = dict(second, supported_scope="Two widths.")
        choices = [shown(first, "Widescreen", group="wide", choice="16:9", screenshot=picture), shown(wide, "Widescreen", group="wide", choice="21:9")]
        def other(name, digit, **more):
            return dict(foreign, id=name, package_identity=digit * 64, package_sha256=digit * 64, asset={"name": name + ".segapatch", "url": REPOSITORY + "/releases/download/v1.0.0/" + name + ".segapatch"}, **more)

        example = shown(other("news-example", "1"), "Example", example=True)
        replaced = shown(other("news-old", "3", superseded_by=foreign["id"] + "@" + foreign["version"]), "Old")
        serve(choices + [example, replaced, shown(foreign, "Other version")])
        q = profile("page")
        script = ["frames 6", "catalog_open", "catalog_refresh", "catalog_wait", "frames 30"] + expect(page="catalog", mods_tab=0, mod_cards=2, mod_standing="not_installed,other_version")
        script += ["mods_tab 1", "frames 6"] + expect(mod_cards=2) + ["mods_older 1", "frames 6"] + expect(mod_cards=3) + ["mods_tab 2", "frames 6"] + expect(mod_cards=0)
        script += ["mods_tab 1", "mod_open news-second", "frames 10"] + expect(mod_page="news-second") + ["key Escape", "frames 6"] + expect(mod_page="-", page="catalog")
        trace, made = run(q, "the page", script)
        r.expect(made.count(picture["url"]) == 1, f"a picture is fetched once: {made}")
        r.expect((q.cache / "catalog-downloads" / "pictures" / (picture["sha256"] + ".png")).read_bytes() == PNG, "the picture is kept for the next time")
        unknown = tmp / "unknown.md"
        unknown.write_bytes(synthetic_rom(9))
        script = ["frames 6", "catalog_open", "frames 30"] + expect(mod_cards=2) + [f"mod_check {q.rom}", "frames 30"] + expect(modal=1, modal_title="Mods for this file", modal_has=sha(q.source))
        script += ["key Escape", "frames 4", f"mod_check {unknown}", "frames 30"] + expect(modal=1, modal_title="No mods for this file")
        trace, made = run(q, "which file is this", script)
        r.expect(made == [], f"a kept picture and a checked file need no request: {made}")
        # one unreadable entry is left out, the rest stays: a newer catalog never empties an older launcher's list
        serve([dict(first, trust="from-the-future"), shown(foreign, "Other version")] + [dict(shown(second, "Second mod"), added_later={"x": 1})])
        run(q, "a newer catalog", ["frames 6", "catalog_open", "catalog_refresh", "catalog_wait", "mods_tab 1", "frames 20"] + expect(catalog_state="fresh", mod_cards=2))

        # 5. installing from the page turns the mod on
        script = ["frames 6", "catalog_open", "catalog_wait", "frames 10", "catalog_download 0", "catalog_wait", "frames 16"] + expect(modal=1, modal_code=1) + ["patch_confirm", "frames 20"]
        serve([shown(first, "First mod")])
        run(profile("install"), "install from the page", ["catalog_refresh"] + script + expect(modal=0) + ["page library", "frames 6"] + OPEN + MODS + expect(variant="patched", mod_status="selected_needs_preparation", messages=1) +
            ["pad_attach", "frames 10"] + press("dpad_left") * 6 + ["pad_seek messages dpad_down 6"])

        # 6. before the new document is published, the old one is read
        (server / INDEX).unlink()
        serve([first], 3, "index-3.json")
        trace, made = run(profile("older"), "format 3", OPEN + MODS + ["catalog_wait", "frames 12"] + expect(catalog_state="fresh", mod_offers="news-first"))
        r.expect([u for u in made if u != RELEASE and u != MAPS] == [URL, URL.replace("index-4", "index-3")], f"the older document is asked for only when the new one is missing: {made}")

    for failure in r.failures:
        print("FAIL:", failure)
    print("launcher_news_gui_test:", "FAILED" if r.failures else "ok")
    return 1 if r.failures else 0


if __name__ == "__main__":
    sys.exit(main())

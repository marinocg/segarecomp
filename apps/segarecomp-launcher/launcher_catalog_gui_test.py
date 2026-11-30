#!/usr/bin/env python3
"""SEG-143-T004 (ADR 0332): the optional official catalog through the real launcher window (SDL dummy video, software renderer). Synthetic identities only.

SEGARECOMP_CATALOG_FIXTURE replaces the TRANSPORT only: the folder is "the server" and every request the launcher makes for the catalog is appended to its
requests.log. Parsing, matching, digests, package validation and approval are the product's. Nothing here touches a network.
  off        the default: the page says so, nothing is listed, refresh and download are refused and NOT ONE request is made (also after turning it on, until a button is pressed)
  states     fresh / saved / offline_saved; matching by exact image; no-match and mismatch (a same-titled package for another image never matches); search and the per-game filter
  approval   every verified download opens the ordinary approval sheet: declining installs nothing; approving installs; quarantine is left empty either way
  failure    a wrong digest, a missing asset, a cancel and turning the catalog off mid-download install nothing

usage: launcher_catalog_gui_test.py <Segarecomp> <fake_segarecomp> <fake_game> <segarecomp-cli> <source root>
Review captures: CATALOG_SHOTS=<dir>.
"""
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import zipfile

from launcher_mods_gui_test import MODS, OPEN, PAD_OPEN, Profile, Runner, expect, press, seek, sha, synthetic_rom

URL = "https://marinocg.github.io/segarecomp-patches/catalog/index.json"
REPOSITORY = "https://github.com/marinocg/segarecomp-patches"


def entry_for(package, game):
    data = package.read_bytes()
    with zipfile.ZipFile(package) as z:
        manifest_bytes = z.read("manifest.json")
    m = json.loads(manifest_bytes)
    revisions = m["source"]["revisions"] if "source" in m else m["revisions"]
    return {
        "id": m["id"], "version": m["version"], "name": m["name"], "platform": "genesis", "source_identity_kind": "cartridge-image-sha256", "bios_requirement": "none",
        "game": game, "game_path": "patches/genesis/synthetic", "source_path": "patches/genesis/synthetic/one", "release": "v1.0.0", "schema_version": 3, "native_abi": 2,
        "capabilities": m["capabilities"], "trust": "trusted-native-source", "executable_code": True, "package_sha256": sha(data), "package_size": len(data),
        "package_identity": sha(manifest_bytes), "images": [{"label": r["label"], "sha256": r["sha256"]} for r in revisions], "license": "MIT",
        "evidence_tier": "synthetic-only", "gameplay": "Unchanged", "supported_scope": "A synthetic fixture mod for the launcher tests.",
        "limitations": ["Synthetic only: no real game is involved."],
        "source_revision": {"repository": REPOSITORY, "commit": "a" * 40}, "build": {"writer": "segarecomp mod pack", "writer_ref": "b" * 40, "deterministic": True},
        "asset": {"name": m["id"] + ".segapatch", "url": REPOSITORY + "/releases/download/v1.0.0/" + m["id"] + ".segapatch"},
    }


def main():
    exe, fake_cli, fake_game, real_cli, root = sys.argv[1:6]
    fixtures = pathlib.Path(root) / "tests/fixtures/mod_scenery"
    r = Runner()
    shots = os.environ.get("CATALOG_SHOTS")

    def shot(name):
        if not shots:
            return []
        scroll = ["scroll_page 330", "frames 6"] if name.startswith("mods-tab") else []   # the Mods list starts below the game header
        return scroll + [f"shot {pathlib.Path(shots) / (name + '.png')}", "frames 3"]

    with tempfile.TemporaryDirectory() as d:
        tmp = pathlib.Path(d)
        server = tmp / "server"
        server.mkdir()
        p = Profile(tmp, "g", exe, fake_cli, fake_game, synthetic_rom(1), "game0.md", os.environ.get("CATALOG_SIZE", "720x520"))
        p.env["SEGARECOMP_CATALOG_FIXTURE"] = str(server)
        log = server / "requests.log"
        quarantine = p.cache / "catalog-downloads" / "quarantine"

        def requests():
            return log.read_text().splitlines() if log.exists() else []

        def leftovers():
            return sorted(f.name for f in quarantine.iterdir()) if quarantine.exists() else []

        def pack(name, image, package_id):
            project = tmp / name
            (project / "src").mkdir(parents=True)
            shutil.copy(fixtures / "provider.c", project / "src/provider.c")
            (project / "mod.toml").write_text((fixtures / "mod.toml").read_text().replace("@@SHA@@", sha(image)).replace("scenery-fixture-native", package_id))
            out = tmp / (name + ".segapatch")
            done = subprocess.run([real_cli, "mod", "pack", str(project), "--out", str(out)], text=True, capture_output=True, timeout=300)
            assert done.returncode == 0, done.stdout + done.stderr
            return out

        mine = pack("mine", p.source, "catalog-fixture-mine")
        other = pack("other", synthetic_rom(2), "catalog-fixture-other")
        # Both entries claim the SAME game name as the library game: only the exact image may decide.
        entries = [entry_for(mine, "MODSTEST"), entry_for(other, "MODSTEST")]
        identity = entries[0]["package_identity"]
        index = json.dumps({"catalog_format": 2, "packages": entries}, indent=1)
        (server / "index.json").write_text(index)
        shutil.copy(mine, server / "catalog-fixture-mine.segapatch")
        stored = p.lib / "patches" / f"{identity}.segapatch"

        def run(name, script, extra=None):
            script = script + ["quit"]
            trace = p.run(script, extra)
            r.check(name, script, trace)
            return trace

        # 1. OFF (the default): nothing listed, every action refused, no request at all
        script = OPEN + MODS + ["catalog_open game", "frames 6"] + expect(page="catalog", catalog_state="off", catalog_entries=0) + shot("catalog-off")
        script += ["catalog_refresh", "catalog_download 0", "frames 10"] + expect(catalog_state="off", modal=0, catalog_downloading=0) + ["catalog_back", "frames 6"] + expect(page="details", details_tab="mods")
        script += ["settings_tab 0", "frames 10", "catalog_open", "frames 6"] + expect(catalog_state="off")
        trace = run("off", script)
        r.expect(requests() == [], f"the catalog is off: no request is made: {requests()}")
        r.expect("catalog=refresh_blocked" in trace and "catalog=download_blocked" in trace, f"both actions are refused while off: {trace!r}")
        settings = p.lib / "launcher-settings.json"
        r.expect(not settings.exists() or "online_catalog" not in settings.read_text(), "an untouched profile does not gain the setting")

        # 2. turning it ON and opening the page still makes no request; only the button does
        script = OPEN + MODS + ["online_catalog 1", "catalog_open game", "frames 20"] + expect(catalog_state="empty", catalog_entries=0)
        run("enabled", script)
        r.expect(requests() == [], f"enabling and opening use no network: {requests()}")
        r.expect('"online_catalog": true' in settings.read_text(), "the opt-in is stored")

        # 3. refresh: the per-game view holds only the exact-image match; the same-titled other image is a mismatch and never matches
        script = OPEN + MODS + ["catalog_open game", "catalog_refresh", "catalog_wait", "frames 8"] + expect(catalog_state="fresh", catalog_entries=1, catalog_status="not_installed") + shot("catalog-match")
        script += ["catalog_only 0", "frames 6"] + expect(catalog_entries=2, catalog_status="not_installed,no_match")
        script += ["catalog_download 1", "frames 6"] + expect(catalog_downloading=0, modal=0)
        script += ["catalog_search FIXTURE-OTHER", "frames 6"] + expect(catalog_entries=1, catalog_status="no_match") + ["catalog_search zzz", "frames 6"] + expect(catalog_entries=0)
        run("matching", script)
        r.expect(requests() == [URL], f"exactly the official catalog was requested, once: {requests()}")

        # 3b. the game's own Mods tab: the installable official mod is a row of the same list (from the saved copy: no request), the other image's is not
        before = requests()
        run("mods tab offers", OPEN + MODS + ["frames 8"] + expect(mod_offers="catalog-fixture-mine", patches=0, modal=0) + shot("mods-tab-offer"))
        r.expect(requests() == before, f"showing a game's mods uses no network: {requests()}")
        script = OPEN + MODS + ["mod_offer_install 0", "catalog_wait", "frames 12"] + expect(page="details", details_tab="mods", modal=1, modal_code=1, patches=0) + ["patch_confirm", "frames 20"]
        script += expect(modal=0, patches=1, mod_offers="-", variant="vanilla", mod_status="installed") + shot("mods-tab-installed") + ["patch_remove 0", "frames 10", "patch_confirm", "frames 20"]
        script += expect(patches=0, mod_offers="catalog-fixture-mine")
        run("mods tab install", script)
        run("mods tab off", OPEN + MODS + ["online_catalog 0", "frames 8"] + expect(mod_offers="-") + ["mod_offer_install 0", "frames 6"] + expect(modal=0, catalog_downloading=0) + ["online_catalog 1"])
        r.expect(leftovers() == [] and not stored.exists(), f"the Mods tab flow leaves nothing behind: {leftovers()}")
        # ... by gamepad, pressing the row's real button: focus stays on it when it turns into Cancel, and pressing again cancels
        button_id = "mod_offer_" + identity[:16]
        (server / "catalog-fixture-mine.segapatch.hold").write_text("")
        script = PAD_OPEN + MODS + ["frames 8"] + seek(button_id) + press("south") + ["frames 20"] + expect(catalog_downloading=1, focus_id=button_id)
        script += press("south") + ["catalog_wait", "frames 20"] + expect(catalog_downloading=0, modal=0, patches=0, focus_id=button_id)
        trace = run("mods tab gamepad", script)
        r.expect("catalog=download_failed code=cancelled" in trace and leftovers() == [], f"the row's Cancel cancels: {trace!r}")
        (server / "catalog-fixture-mine.segapatch.hold").unlink()

        # 3c. cancellation at the completion boundary, deterministically: the worker has FINISHED (verified file published) when the player acts, before the UI reads it
        for label, actions in (("cancel", "cancel"), ("off", "disable"), ("off and on again", "disable,enable")):
            script = OPEN + MODS + ["frames 8", f"catalog_complete_then download {actions}", "frames 20"] + expect(modal=0, patches=0, variant="vanilla", catalog_pending=0, catalog_downloading=0)
            trace = run("completed then " + label, script)
            r.expect("catalog=completed_unconsumed" in trace and not any(l in ("patch=preview_ok", "patch=installed", "catalog=download_verified") for l in trace),
                     f"completed then {label}: no sheet, no install: {trace!r}")
            r.expect(leftovers() == [] and not stored.exists(), f"completed then {label}: nothing is left: {leftovers()}")
            if "disable" in actions and "enable" not in actions:
                run("on again", OPEN + MODS + ["online_catalog 1"])
        # ... verified and waiting behind another sheet: Cancel still wins and no approval sheet follows
        script = OPEN + MODS + ["frames 8", "catalog_complete_then download sheet", "frames 12"] + expect(modal=1, catalog_pending=1) + ["catalog_cancel", "frames 6"] + expect(catalog_pending=0)
        script += ["key Escape", "frames 20"] + expect(modal=0, patches=0)
        trace = run("cancel while waiting", script)
        r.expect("catalog=download_verified" in trace and "catalog=download_failed code=cancelled" in trace and "patch=preview_ok" not in trace and leftovers() == [], f"waiting download cancelled: {trace!r} {leftovers()}")
        # ... and without a cancel the same boundary opens the ordinary approval sheet (success is preserved)
        script = OPEN + MODS + ["frames 8", "catalog_complete_then download", "frames 20"] + expect(modal=1, modal_code=1, patches=0) + ["key Escape", "frames 12"] + expect(modal=0, patches=0)
        trace = run("completed", script)
        r.expect("patch=preview_ok" in trace and leftovers() == [], f"an uncancelled completion reaches the sheet: {trace!r}")
        # ... a refresh that had completed before off-and-on is not applied as this session's result
        script = OPEN + MODS + ["catalog_open game", "catalog_complete_then refresh disable,enable", "frames 20"] + expect(catalog_state="saved")
        trace = run("refresh completed then off and on", script)
        r.expect("catalog=refresh_cancelled" in trace and "catalog=refreshed" not in trace, f"the cancelled refresh result is dropped: {trace!r}")
        # ... and the same while the older cancelled transfer is still finishing
        (server / "catalog-fixture-mine.segapatch.hold").write_text("")
        script = OPEN + MODS + ["mod_offer_install 0", "frames 10", "online_catalog 0", "online_catalog 1", "catalog_wait", "frames 20"] + expect(modal=0, patches=0, catalog_pending=0, mod_offers="catalog-fixture-mine")
        trace = run("off and on during a transfer", script)
        r.expect("catalog=download_failed code=cancelled" in trace and "patch=preview_ok" not in trace and leftovers() == [], f"old transfer stays cancelled: {trace!r} {leftovers()}")
        (server / "catalog-fixture-mine.segapatch.hold").unlink()

        # 3d. capability metadata: an unknown name is never installable; a known unserved one is offered only as unconfirmed
        keep = (server / "index.json").read_text()
        saved_copy = p.cache / "catalog-downloads" / "index.json"
        for label, extra, status, offers in (("unknown capability", "render.holograms", "unsupported_format", "-"), ("unserved capability", "present.transform", "compatibility_unconfirmed", "catalog-fixture-mine")):
            altered = [dict(entries[0], capabilities=entries[0]["capabilities"] + [extra]), entries[1]]
            (server / "index.json").write_text(json.dumps({"catalog_format": 2, "packages": altered}))
            script = OPEN + MODS + ["catalog_open game", "catalog_refresh", "catalog_wait", "frames 8"] + expect(catalog_status=status, mod_offers=offers)
            script += ["catalog_back", "frames 8"] + shot("mods-tab-" + extra.replace(".", "-"))
            if status == "unsupported_format":
                script += ["catalog_open game", "catalog_download 0", "frames 6"] + expect(catalog_downloading=0, modal=0)
            run(label, script)
        # ... and "unconfirmed" never hides that the publisher replaced the version
        replaced = [dict(entries[0], capabilities=entries[0]["capabilities"] + ["present.transform"], superseded_by=entries[1]["id"] + "@" + entries[1]["version"]), entries[1]]
        (server / "index.json").write_text(json.dumps({"catalog_format": 2, "packages": replaced}))
        run("superseded and unconfirmed", OPEN + MODS + ["catalog_open game", "catalog_refresh", "catalog_wait", "frames 8"] + expect(catalog_status="superseded", mod_offers="-"))
        (server / "index.json").write_text(keep)
        run("restore the catalog", OPEN + MODS + ["catalog_open game", "catalog_refresh", "catalog_wait", "frames 8"] + expect(catalog_status="not_installed"))

        # 4. a verified download ALWAYS opens the approval sheet; declining installs and keeps nothing
        before_decline = requests()
        script = OPEN + MODS + ["catalog_open game", "frames 6"] + expect(catalog_state="saved", catalog_entries=1)
        script += ["catalog_download 0", "catalog_wait", "frames 12"] + expect(modal=1, modal_code=1, patches=0) + shot("catalog-approval") + ["key Escape", "frames 12"] + expect(modal=0, patches=0, catalog_status="not_installed")
        trace = run("decline", script)
        r.expect("catalog=download_verified" in trace and "patch=declined_approval" in trace, f"verified, then declined: {trace!r}")
        r.expect(not stored.exists() and leftovers() == [], f"declining stores nothing: {leftovers()}")
        r.expect(requests()[len(before_decline):] == [entries[0]["asset"]["url"]], f"the saved copy needs no request; the download is the pinned asset: {requests()}")

        # 5. approving installs exactly those bytes; nothing is selected or built by itself
        script = OPEN + MODS + ["catalog_open game", "catalog_download 0", "catalog_wait", "frames 12"] + expect(modal=1, modal_code=1) + ["patch_confirm", "frames 20"]
        script += expect(modal=0, patches=1, variant="vanilla", catalog_status="installed") + shot("catalog-installed") + ["catalog_download 0", "frames 6"] + expect(catalog_downloading=0)
        trace = run("approve", script)
        r.expect(stored.is_file() and stored.read_bytes() == mine.read_bytes() and leftovers() == [], f"the library holds the verified bytes, quarantine is empty: {leftovers()}")
        r.expect(not any("build=started" in l for l in trace), "installing builds nothing")

        # remove it again so the failure cases start from "not installed"
        run("remove", OPEN + MODS + ["patch_remove 0", "frames 10", "patch_confirm", "frames 20"] + expect(patches=0))

        # 6. offline: the saved copy stays usable and says why; a failed asset or a wrong digest installs nothing
        (server / "index.json").unlink()
        good = (server / "catalog-fixture-mine.segapatch").read_bytes()
        (server / "catalog-fixture-mine.segapatch").write_bytes(good[:-1] + bytes([good[-1] ^ 1]))
        script = OPEN + MODS + ["catalog_open game", "catalog_refresh", "catalog_wait", "frames 8"] + expect(catalog_state="offline_saved", catalog_entries=1) + shot("catalog-offline")
        script += ["catalog_download 0", "catalog_wait", "frames 12"] + expect(modal=0, patches=0) + shot("catalog-digest-refused")
        trace = run("digest", script)
        r.expect("catalog=download_failed code=digest" in trace and leftovers() == [] and not stored.exists(), f"a wrong digest is discarded: {trace!r} {leftovers()}")
        (server / "catalog-fixture-mine.segapatch").unlink()
        script = OPEN + MODS + ["catalog_open game", "catalog_download 0", "catalog_wait", "frames 12"] + expect(modal=0, patches=0)
        trace = run("missing", script)
        r.expect("catalog=download_failed code=unavailable" in trace, f"an unavailable asset: {trace!r}")
        (server / "catalog-fixture-mine.segapatch").write_bytes(good)

        # 7. cancel, and turning the catalog off while a download runs
        (server / "catalog-fixture-mine.segapatch.hold").write_text("")
        script = OPEN + MODS + ["catalog_open game", "catalog_download 0", "frames 20"] + expect(catalog_downloading=1) + shot("catalog-downloading")
        script += ["catalog_cancel", "catalog_wait", "frames 12"] + expect(catalog_downloading=0, modal=0, patches=0)
        trace = run("cancel", script)
        r.expect("catalog=download_failed code=cancelled" in trace and leftovers() == [], f"cancel leaves nothing: {trace!r} {leftovers()}")
        script = OPEN + MODS + ["catalog_open game", "catalog_download 0", "frames 10", "online_catalog 0", "catalog_wait", "frames 12"] + expect(catalog_state="off", catalog_entries=0, modal=0, patches=0)
        run("disable while downloading", script)
        before = requests()
        run("off again", OPEN + MODS + ["catalog_open game", "catalog_refresh", "catalog_download 0", "frames 10"] + expect(catalog_state="off"))
        r.expect(requests() == before and leftovers() == [], f"off again: no further request: {requests()[len(before):]}")
        # 7b. a data move that finishes while a download is still open: nothing is handed over, installed or kept (the old folder is no longer the library).
        # Linux only: it needs a profile at its DEFAULT data folder, which only XDG_DATA_HOME redirects reliably, and it must never touch a real one.
        if sys.platform.startswith("linux"):
            mover = Profile(tmp, "mv", exe, fake_cli, fake_game, p.source, "game0.md")
            mover.env["SEGARECOMP_CATALOG_FIXTURE"] = str(server)
            (server / "index.json").write_text(index)
            destination = tmp / "moved-data"
            destination.mkdir()
            for key in ("SEGARECOMP_CACHE_DIR", "SEGARECOMP_LIBRARY_DIR"):
                mover.env.pop(key)
            mover.env.update(HOME=str(tmp / "mv-home"), XDG_DATA_HOME=str(tmp / "mv-home/share"), SEGARECOMP_DATA_BOOTSTRAP=str(tmp / "mv-pointer" / "location.json"))
            (server / "catalog-fixture-mine.segapatch.hold").unlink()
            (server / "catalog-fixture-mine.segapatch.hold").write_text("")
            subprocess.run([exe, "--import", str(mover.rom)], env=mover.env, timeout=60, check=True, capture_output=True)
            own_root = tmp / "mv-home/share/Segarecomp"
            isolated = (own_root / "library" / "library.json").is_file()
            r.expect(isolated, "the data-move profile must live in the temporary folder; the move is not run otherwise")
            if isolated:
                script = OPEN + MODS + ["online_catalog 1", "catalog_open game", "catalog_refresh", "catalog_wait", "catalog_download 0", "frames 10"] + expect(catalog_downloading=1)
                script += ["dm_open", f"dm_destination {destination}", "dm_wait", "dm_confirm", "dm_wait", "catalog_wait", "frames 20"] + expect(dm_outcome="completed:", catalog_downloading=0, modal=0) + ["quit"]
                trace = mover.run(script)
                r.check("data move", script, trace)
                r.expect("catalog=download_failed code=cancelled" in trace and "patch=installed" not in trace, f"the move stops the download: {trace!r}")
                r.expect(not list(tmp.glob("mv-home/**/*.segapatch")) and not list(destination.glob("**/*.segapatch")), "no package is left in either location")
        (server / "catalog-fixture-mine.segapatch.hold").unlink(missing_ok=True)

        # 8. no match: a library without any listed image; the whole catalog says so for every entry, the per-game view is empty
        q = Profile(tmp, "n", exe, fake_cli, fake_game, synthetic_rom(3), "game0.md")
        q.env["SEGARECOMP_CATALOG_FIXTURE"] = str(server)
        (server / "index.json").write_text(index)
        script = OPEN + MODS + ["online_catalog 1", "catalog_open game", "catalog_refresh", "catalog_wait", "frames 8"] + expect(catalog_state="fresh", catalog_entries=0) + shot("catalog-no-match")
        script += ["catalog_only 0", "frames 6"] + expect(catalog_entries=2, catalog_status="no_match,no_match") + ["catalog_download 0", "frames 6"] + expect(catalog_downloading=0, modal=0, patches=0) + ["quit"]
        r.check("no match", script, q.run(script))

        # 9. a refused (invalid) catalog is never shown: with no saved copy the page reports the failure
        fresh = Profile(tmp, "bad", exe, fake_cli, fake_game, synthetic_rom(1), "game0.md")
        fresh.env["SEGARECOMP_CATALOG_FIXTURE"] = str(server)
        (server / "index.json").write_text(index.replace('"license": "MIT"', '"license": "MIT", "surprise": 1', 1))
        script = OPEN + MODS + ["online_catalog 1", "catalog_open game", "catalog_refresh", "catalog_wait", "frames 8"] + expect(catalog_state="failed", catalog_entries=0) + ["quit"]
        r.check("refused catalog", script, fresh.run(script))

    for failure in r.failures:
        print("FAIL:", failure)
    print("launcher_catalog_gui_test:", "FAILED" if r.failures else "ok")
    return 1 if r.failures else 0


if __name__ == "__main__":
    sys.exit(main())

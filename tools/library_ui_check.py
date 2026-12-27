#!/usr/bin/env python3
"""Offline library layout and navigation smoke check. Runs only the hidden launcher.

    python3 tools/library_ui_check.py LAUNCHER [--keep DIR]

Use a current San Andreas launcher built from this tree. No release checks or games are started.
"""
import contextlib
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import launcher_hits as lh  # noqa: E402
import freshness  # noqa: E402


def main():
    args = sys.argv[1:]
    keep = lh.pop_option(args, "--keep")
    if len(args) != 1:
        sys.exit("usage: library_ui_check.py LAUNCHER [--keep DIR]")
    exe = os.path.abspath(args[0])
    freshness.guard("launcher", exe, strict=True)
    if keep:
        os.makedirs(keep, exist_ok=True)
        folder = contextlib.nullcontext(tempfile.mkdtemp(prefix="library-ui-", dir=keep))
    else:
        folder = tempfile.TemporaryDirectory(prefix="library-ui-")
    with folder as work, tempfile.TemporaryDirectory(prefix="preferences-", dir=work) as prefs:
        env = lh.scratch_env(os.path.join(work, "env"), PS2X_HIDDEN="1", SA_LAUNCHER_SAVE_SETTINGS="0")
        prefs_env = lh.scratch_env(prefs, PS2X_HIDDEN="1", SA_LAUNCHER_SAVE_SETTINGS="1")
        for scratch in (env, prefs_env):
            scratch["DT_SHARED_ROOT"] = scratch["SA_HOME_DEFAULT"]
            scratch.pop("SA_LIBRARY_CONFIGURE", None)
            scratch.pop("SA_LAUNCHER_CAPS", None)
        serial = 0

        def look(size, mobile=False, script="", screen="", sheet="", settings=False, wait=1.2, title="", pad="", demo=""):
            nonlocal serial
            serial += 1
            out = os.path.join(work, "frame-%02d" % serial)
            cmd = [exe, "--screenshot", out + ".png", "--library", "--size", size,
                   "--scale", "1", "--wait", str(wait), "--hits", out + ".hits", "--state"]
            if title:
                cmd[3:4] = ["--library-game", title]
            if screen:
                cmd += ["--screen", screen]
            if mobile:
                cmd += ["--caps", "mobile", "--touch"]
            if demo:
                cmd += ["--demo", demo]
            if script:
                cmd += ["--touch-script", script]
            p = subprocess.run(cmd, cwd=work, env=dict(prefs_env if settings else env, SA_LAUNCHER_PAD_SCRIPT=pad), capture_output=True, text=True, timeout=60)
            if p.returncode or not os.path.isfile(out + ".hits"):
                raise AssertionError("launcher failed: " + p.stderr[-2000:])
            if sheet and not any(line.startswith("state: sheet=" + sheet + " ") for line in p.stdout.splitlines()):
                raise AssertionError("expected sheet " + sheet + ": " + p.stdout[-2000:])
            return lh.read_hits(out + ".hits")

        def cards(hits):
            return [h for h in hits if h.label.startswith(("#library-card", "#library-preview")) and h.on and h.w > 0 and h.h > 0]

        def require(value, description):
            if not value:
                raise AssertionError(description)
            print("ok   ", description)

        def no_cover_actions(hits):
            return not any(h.label in ("Choose cover", "Remove cover", "Download cover") or
                           h.label.startswith(("#choose-cover", "#remove-cover-", "#download-cover-")) for h in hits)

        # Card IDs are stable compiled indices. Read the visual order row by row.
        builtin_order = ["#library-card#1", "#library-card#2", "#library-preview#0", "#library-card#0", "#library-preview#1", "#library-card#3"]

        for size, mobile in [("1200x800", False), ("390x844", True), ("844x390", True)]:
            hits = look(size, mobile)
            tiles = cards(hits)
            visual = sorted(tiles, key=lambda card: (round(card.y), card.x))
            require([card.label for card in visual if card.label in builtin_order] == builtin_order,
                    size + " places all six games alphabetically")
            columns = 3 if size == "390x844" else 6
            require(sum(abs(t.y - visual[0].y) < 2 for t in tiles) == columns,
                    size + " shows the expected number of cards in the first row")
            require(all(h.x >= 0 and h.y >= 0 and h.w > 0 and h.h > 0 for h in tiles),
                    size + " card bounds are positive")
            require(not any(lh.hits_overlap(a, b) for i, a in enumerate(tiles) for b in tiles[i + 1:]),
                    size + " cards do not overlap")
            require(any(abs(a.y - b.y) < 2 and a.x != b.x for i, a in enumerate(tiles) for b in tiles[i + 1:]),
                    size + " has multiple columns")
            settings = lh.find_hit(hits, "#launcher-settings" if mobile else "Launcher settings")
            discord = lh.find_hit(hits, "#library-discord")
            require(settings and discord and discord.x > settings.x and not lh.hits_overlap(settings, discord),
                    size + " Discord follows launcher settings with its own hit target")
            notice = look(size, mobile, demo="announcement")
            close = lh.find_hit(notice, "#dismiss-library-announcement")
            request = lh.find_hit(notice, "Request a game")
            require(close and request and request.h >= (40 if mobile else 30) and
                    not any(lh.hits_overlap(close, tile) for tile in cards(notice)),
                    size + " migration notice preserves the request button and grid")
            if mobile:
                gear = lh.find_hit(hits, "#launcher-settings")
                require(gear is not None and len(lh.find_all(hits, "#brand")) == 1,
                        size + " touch header offers the library brand and settings gear")
                require(not lh.hits_overlap(gear, lh.find_hit(hits, "#brand")), size + " touch header targets are separate")
                if size == "844x390":
                    request = lh.find_hit(hits, "Request a game")
                    require(request and request.y + request.h <= 389, "landscape leaves room below the request button")
            if size == "390x844":
                migration = look(size, True, screen="sheet:import", sheet="import")
                review = lh.find_hit(migration, "Check old saves ZIP")
                apply = lh.find_hit(migration, "Import saves only")
                require(review and apply and review.y < apply.y and not lh.hits_overlap(review, apply),
                        "the save checker and importer use distinct targets in reading order")
                require(lh.find_hit(migration, "Full transfer backups") and lh.find_hit(migration, "#brand"),
                        "full backups remain separate and the import view retains the home button")
                gear_route = lh.tap(*lh.center(gear), 0.4)
                options = look(size, True, gear_route, sheet="launcher")
                require(all(lh.find_hit(options, label) for label in ("Appearance", "Language", "RetroAchievements")),
                        "touch gear opens the launcher options")
                require(all(lh.find_hit(options, label) for label in ("About", "Licences")) and
                        not lh.find_hit(options, "Linked launchers"),
                        "phone settings include project information without desktop linking")
                for label, target in (("About", "about"), ("Licences", "library-licences")):
                    entry = lh.find_hit(options, label)
                    route = lh.join(gear_route, lh.tap(*lh.center(entry), 0.8))
                    info = look(size, True, route, sheet=target, wait=1.6)
                    back = lh.find_hit(info, "Back")
                    require(back and lh.find_hit(info, "Project page" if label == "About" else "Parts by others"),
                            "phone opens " + label + " from launcher settings")
                    back_route = lh.join(route, lh.tap(*lh.center(back), 1.2))
                    require(lh.find_hit(look(size, True, back_route, sheet="launcher", wait=1.9), label),
                            "phone Back from " + label + " returns to launcher settings")
                options_back = lh.find_hit(options, "Back")
                require(options_back is not None, "touch launcher options have Back")
                returned = look(size, True, lh.join(gear_route, lh.tap(*lh.center(options_back), 0.8)), sheet="library")
                require(bool(cards(returned)), "touch launcher settings Back returns to library")
                sa = lh.find_hit(hits, "#library-card#0")
                detail_route = lh.tap(*lh.center(sa), 0.4)
                detail = look(size, True, detail_route, sheet="detail")
                back = lh.find_hit(detail, "Back")
                require(back is not None, "portrait details offer Back")
                scrolled = lh.join(detail_route, lh.drag_script((195, 715), (195, 360), 0.8))
                lower = look(size, True, scrolled, sheet="detail", wait=2.2)
                require(no_cover_actions(detail) and no_cover_actions(lower), "portrait details leave covers to settings")
                returned = look(size, True, lh.join(detail_route, lh.tap(*lh.center(back), 0.8)), sheet="library")
                require(bool(cards(returned)), "portrait Back returns to library")
                ready = look(size, True, detail_route, sheet="detail", demo="update-pack-keep")
                enter = lh.find_hit(ready, "Open game")
                require(enter and not lh.find_hit(ready, "Play"), "a ready title opens its launcher first")
                home = look(size, True, lh.join(detail_route, lh.tap(*lh.center(enter), 0.85)),
                            sheet="none", demo="update-pack-keep", wait=1.8)
                require(lh.find_hit(home, "Play") and lh.find_hit(home, "#card-pack"),
                        "Open game lands on Home with the player's Play button and pack")

        # The first direction picks a cover. Desktop has one row, portrait has two.
        # The same input handler drives normal windows and RecompLauncher.
        portrait = look("390x844", True, pad="down@0.3,down@0.5,a@0.7", sheet="detail", wait=1.6)
        require(lh.find_hit(portrait, "Manage game") is not None, "pad down selects San Andreas in the second row")
        returned = look("1200x800", pad="down@0.3,right@0.5,a@0.7,b@1.2", sheet="library", wait=1.9)
        require(bool(cards(returned)), "pad Back returns from the adjacent game to the library")
        settings_pad = look("1200x800", pad="down@0.3,up@0.5,right@0.7,right@0.9,a@1.1", sheet="launcher", wait=1.9)
        require(lh.find_hit(settings_pad, "Language") is not None, "pad crosses the title bar to launcher settings")

        hits = look("1200x800")
        removed = ("#library-layout", "#library-search", "#library-query", "#library-rank", "#library-options")
        require(all(lh.find_hit(hits, label, enabled=False) is None for label in removed),
                "the catalogue grid has no secondary toolbar or controls for layout, search or ranking")

        size = "1200x800"
        brand = lh.find_hit(hits, "#brand")
        require(len(lh.find_all(hits, "#brand")) == 1 and lh.find_hit(hits, "#library-back") is None,
                "catalogue launch has one brand control and no implicit game to go back to")
        require(lh.find_hit(hits, "Language") is None, "the library bar has no duplicate language control")
        require(bool(cards(look(size, script=lh.tap(*lh.center(brand), 0.4, hover=True), sheet="library"))),
                "DiscTailor stays in the catalogue")
        # Show the bottom of the grid even when preview cards add another row.
        request_size = "1200x1400"
        request = lh.find_hit(look(request_size), "Request a game")
        require(request is not None, "the catalogue offers Request a game")
        look(request_size, script=lh.tap(*lh.center(request), 0.4, hover=True), sheet="request")
        hub = lh.find_hit(hits, "Launcher settings")
        require(hub is not None, "the launcher navigation offers Launcher settings")
        library_route = lh.tap(*lh.center(hub), 0.4, hover=True)
        options = look(size, script=library_route, sheet="launcher")
        require(not any("#library-palette" in h.path or "#library-motion" in h.path for h in options),
                "launcher settings puts the appearance controls on their own page")
        options_back = lh.find_hit(options, "Back")
        require(options_back is not None, "launcher settings offers Back")
        returned = look(size, script=lh.join(library_route, lh.tap(*lh.center(options_back), 0.8, hover=True)),
                        sheet="library")
        require(bool(cards(returned)), "launcher settings Back returns to the library")

        def subpage(label, sheet):
            entries = lh.find_all(options, label)
            require(len(entries) == 1, label + " has a single entry in launcher settings")
            route = lh.tap(*lh.center(entries[0]), 0.4, hover=True)
            page = look(size, screen="sheet:launcher", sheet=sheet, script=route)
            back = lh.find_hit(page, "Back")
            require(back is not None, label + " offers Back")
            returned = look(size, screen="sheet:launcher", sheet="launcher",
                            script=lh.join(route, lh.tap(*lh.center(back), 0.8, hover=True)))
            require(lh.find_hit(returned, label) is not None, label + " Back returns to launcher settings")
            return page

        language_page = subpage("Language", "language")
        require(any("#lang" in h.label for h in language_page), "Language click opens interface language choices")
        subpage("RetroAchievements", "account")
        covers = subpage("Cover files", "covers")
        require(len([h for h in covers if h.label.startswith("#choose-cover")]) == 6 and
                len([h for h in covers if h.label.startswith("#download-cover-")]) == 6 and
                lh.find_hit(covers, "Import covers") and lh.find_hit(covers, "#automatic-cover-downloads"),
                "settings offers a picker and download for each title, folder import and an automatic switch")
        subpage("Catalogue and updates", "sources")
        about = subpage("About", "about")
        require(lh.find_hit(about, "Discord") and lh.find_hit(about, "Project page"),
                "About offers community and project links")
        licences = subpage("Licences", "library-licences")
        require(lh.find_hit(licences, "This app") and lh.find_hit(licences, "Parts by others"),
                "Licences includes the project and third-party notices")
        linked = subpage("Linked launchers", "links")
        require(all([h.label for h in lh.find_all(linked, label)] == [label + "##link-lcs"]
                    for label in ("Locate launcher folder", "Choose launcher file")),
                "the two Stories games share one manual launcher link")
        appearance = subpage("Appearance", "appearance")
        violet = lh.find_hit(appearance, "Violet", path="#library-palette")
        emerald = lh.find_hit(appearance, "Emerald", path="#library-palette")
        still = lh.find_hit(appearance, "Still", path="#library-motion")
        waves = lh.find_hit(appearance, "Waves", path="#library-motion")
        require(all(h is not None for h in (violet, emerald, still, waves)),
                "Appearance offers separate palette and motion controls")

        sa_tile = lh.find_hit(hits, "#library-card#0")
        require(sa_tile is not None, "San Andreas card is available to manage")
        detail_route = lh.tap(*lh.center(sa_tile), 0.4, hover=True)
        detail = look(size, script=detail_route, sheet="detail")
        manage = lh.find_hit(detail, "Manage game")
        require(manage is not None, "San Andreas detail offers Manage game")
        manage_route = lh.join(detail_route, lh.tap(*lh.center(manage), 0.8, hover=True))
        management = look(size, script=manage_route, sheet="settings")
        game_options = lh.find_hit(management, "Game settings")
        require(lh.find_hit(management, "#auto-start") is not None, "Manage game includes title-specific startup")
        require(not any(lh.find_hit(management, label, enabled=False) for label in
                        ("Launcher settings", "Open game library", "Appearance", "Language", "Other games")) and
                not any("#other-" in h.label or "#library-palette" in h.path or "#library-motion" in h.path for h in management),
                "Manage game excludes shared preferences and redundant catalogue links")
        for header in ("#brand", "Library"):
            entry = lh.find_hit(management, header)
            require(entry is not None, "Manage game retains " + header + " in the header")
            opened = look(size, screen="sheet:settings", sheet="library", script=lh.tap(*lh.center(entry), 0.4, hover=True))
            require(len(cards(opened)) == len(cards(hits)), header + " returns to the full catalogue")
        for title in ("sa", "bully", "lcs", "vcs"):
            card = look(size, title=title, sheet="detail")
            require(lh.find_hit(card, "Back") and no_cover_actions(card),
                    title + " opens a catalogue card without duplicate artwork tools")
            require(not any(h.label.startswith(("Locate launcher folder", "Choose launcher file")) for h in card),
                    title + " keeps desktop linking in launcher settings")
            if title == "bully":
                photos = [h for h in card if h.label.startswith("#preview-photo#") and h.on]
                require(len(photos) == 3 and not any(lh.hits_overlap(a, b) for i, a in enumerate(photos) for b in photos[i+1:]),
                        "three independent preview photos are selectable while the game is unreleased")
                compared = look(size, title=title, sheet="detail", script=lh.tap(*lh.center(photos[-1]), 0.4, hover=True))
                blocked = ("Releases", "Open the launcher", "Open game", "Set up this game", "Manage game", "Play",
                           "Install", "Update", "Locate launcher folder", "Choose launcher file", "Check for updates",
                           "Check releases", "Project page", "Releases and installation")
                require(not any(lh.find_hit(view, label, enabled=False) for view in (card, compared) for label in blocked),
                        "private game offers no download, setup, link, update or launch")
        require(len(cards(look(size, title="unknown", sheet="library"))) == len(cards(hits)),
                "unknown shortcut stays in the catalogue")
        if game_options is not None:
            game = look(size, screen="sheet:settings", script=lh.tap(*lh.center(game_options), 0.4, hover=True),
                        sheet="gamesettings")
            require(not any("#library-palette" in h.path or "#library-motion" in h.path for h in game),
                    "Game settings contains no launcher palette or motion controls")
            settings_back = lh.find_hit(game, "Back")
            require(settings_back is not None, "Game settings offers Back")
            returned = look(size, screen="sheet:settings",
                            script=lh.join(lh.tap(*lh.center(game_options), 0.4, hover=True),
                                           lh.tap(*lh.center(settings_back), 0.8, hover=True)), sheet="settings")
            require(lh.find_hit(returned, "#auto-start") is not None, "Game settings Back returns to Manage game")
        else:
            look(size, screen="sheet:gamesettings", sheet="none")
            print("ok    launcher without the settings-dump capability cannot open Game settings")

        ini = os.path.join(prefs_env["SA_HOME"], "launcher.ini")

        with open(ini, "w", encoding="utf-8") as f:
            f.write("check_updates=0\n")

        def saved_checks():
            with open(ini, encoding="utf-8") as f:
                values = dict(line.strip().split("=", 1) for line in f if line.startswith("check_") and "=" in line)
            return values.get("check_updates"), values.get("check_launcher_updates")

        def saved_appearance():
            with open(ini, encoding="utf-8") as f:
                values = dict(line.strip().split("=", 1) for line in f
                              if line.startswith(("library_palette=", "library_motion=")))
            return values.get("library_palette"), values.get("library_motion")

        look(size, screen="sheet:appearance", sheet="appearance", settings=True,
             script=lh.join(lh.tap(*lh.center(violet), 0.4, hover=True),
                            lh.tap(*lh.center(still), 0.8, hover=True)))
        require(saved_appearance() == ("violet", "still"), "palette and motion save to scratch launcher.ini")

        require(saved_checks() == ("0", "0"), "legacy opt-out applies to both update checks")
        tall = look("1200x1800", screen="sheet:sources", sheet="sources", settings=True)
        toggle = lh.find_hit(tall, "#check-launcher-updates")
        require(toggle is not None, "the launcher has its own release switch")
        look("1200x1800", screen="sheet:sources", sheet="sources", settings=True,
             script=lh.tap(*lh.center(toggle), 0.4, hover=True))
        require(saved_checks() == ("0", "1"), "enabling launcher updates preserves the game opt-out")

        # Every capture starts a fresh launcher. Change one control at a time
        # so the saved value of the other proves it was read back.
        look(size, screen="sheet:appearance", sheet="appearance", settings=True,
             script=lh.tap(*lh.center(emerald), 0.4, hover=True))
        require(saved_appearance() == ("emerald", "still"), "palette changes retain the motion loaded after reopening")
        look(size, screen="sheet:appearance", sheet="appearance", settings=True,
             script=lh.tap(*lh.center(waves), 0.4, hover=True))
        require(saved_appearance() == ("emerald", "waves"), "motion changes retain the palette loaded after reopening")
        require(saved_checks() == ("0", "1"), "the two update preferences survive a restart")
    print("Library UI check passed")


if __name__ == "__main__":
    main()

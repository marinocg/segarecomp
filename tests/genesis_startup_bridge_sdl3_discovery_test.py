#!/usr/bin/env python3
"""SEG-153: bridge.find_sdl3() takes the private dependencies of a STATIC libSDL3.a from its own pkg-config file.

Synthetic SDL3 prefixes only (an empty static library and a hand-written sdl3.pc). The CI image's vcpkg Linux SDL3 is static and now needs fribidi at the final
link, which a plain `-lSDL3` missed (undefined references). The first three link flags (`-L`, the folder, the rpath) are indexed by callers and never change."""
import importlib.util
import os
import pathlib
import shutil
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("bridge", ROOT / "tools" / "genesis_startup_bridge.py")
bridge = importlib.util.module_from_spec(spec)
sys.modules["bridge"] = bridge
spec.loader.exec_module(bridge)


def prefix(root, name, files, pc_libs=None):
    base = pathlib.Path(root) / name
    (base / "include" / "SDL3").mkdir(parents=True)
    (base / "include" / "SDL3" / "SDL.h").write_text("")
    lib = base / "lib"
    lib.mkdir()
    for f in files:
        (lib / f).write_text("")
    if pc_libs is not None:
        (lib / "pkgconfig").mkdir()
        (lib / "pkgconfig" / "sdl3.pc").write_text(
            f"prefix={base}\nlibdir={lib}\nName: sdl3\nDescription: synthetic\nVersion: 3.0.0\nLibs: -L${{libdir}} -lSDL3\nLibs.private: {pc_libs}\n")
    return base


def main():
    if sys.platform == "win32" or shutil.which("pkg-config") is None:
        print("SKIP: pkg-config is not available")
        return 77
    with tempfile.TemporaryDirectory() as t:
        old = os.environ.get("SDL3_PREFIX")
        try:
            static = prefix(t, "static", ["libSDL3.a"], "-lm -lfribidi -pthread")
            os.environ["SDL3_PREFIX"] = str(static)
            compile_flags, link = bridge.find_sdl3()
            assert compile_flags == ["-I", str(static / "include")], compile_flags
            assert link[:3] == ["-L", str(static / "lib"), "-Wl,-rpath," + str(static / "lib")], link
            assert "-lSDL3" in link and "-lfribidi" in link and "-lm" in link, link

            sibling = prefix(t, "sibling", ["libSDL3.a", "libfribidi.a"], "-lm")
            os.environ["SDL3_PREFIX"] = str(sibling)
            _, link = bridge.find_sdl3()
            assert link.count("-lfribidi") == 1 and "-lSDL3" in link, link

            # a pkg-config that fails to answer (here: a hang, simulated with a stub on PATH) keeps the plain flags
            hang = prefix(t, "hang", ["libSDL3.a"], "-lm")
            stub = pathlib.Path(t) / "stubbin"
            stub.mkdir()
            (stub / "pkg-config").write_text("#!/bin/sh\nsleep 60\n")
            (stub / "pkg-config").chmod(0o755)
            saved_path, saved_timeout = os.environ["PATH"], bridge.subprocess.run
            os.environ["PATH"] = str(stub) + os.pathsep + saved_path
            os.environ["SDL3_PREFIX"] = str(hang)
            real_run = bridge.subprocess.run
            bridge.subprocess.run = lambda *a, **k: real_run(*a, **{**k, "timeout": 1})
            try:
                _, link = bridge.find_sdl3()
            finally:
                bridge.subprocess.run = real_run
                os.environ["PATH"] = saved_path
            assert link == ["-L", str(hang / "lib"), "-Wl,-rpath," + str(hang / "lib"), "-lSDL3"], link

            shared = prefix(t, "shared", ["libSDL3.a", "libSDL3.so.0"], "-lfribidi")
            os.environ["SDL3_PREFIX"] = str(shared)
            _, link = bridge.find_sdl3()
            assert link == ["-L", str(shared / "lib"), "-Wl,-rpath," + str(shared / "lib"), "-lSDL3"], link

            nopc = prefix(t, "nopc", ["libSDL3.a"])
            os.environ["SDL3_PREFIX"] = str(nopc)
            _, link = bridge.find_sdl3()
            assert link[-1] == "-lSDL3" and "-lfribidi" not in link, link

            broken = prefix(t, "broken", ["libSDL3.a"], None)
            (broken / "lib" / "pkgconfig").mkdir()
            (broken / "lib" / "pkgconfig" / "sdl3.pc").write_text("not a pkg-config file\n")
            os.environ["SDL3_PREFIX"] = str(broken)
            _, link = bridge.find_sdl3()
            assert link == ["-L", str(broken / "lib"), "-Wl,-rpath," + str(broken / "lib"), "-lSDL3"], link
        finally:
            if old is None:
                os.environ.pop("SDL3_PREFIX", None)
            else:
                os.environ["SDL3_PREFIX"] = old
    print("genesis_startup_bridge_sdl3_discovery_test: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())

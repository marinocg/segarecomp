#!/usr/bin/env python3
"""SEG-143-T003: drives launcher_catalog_test with synthetic schema 3 packages (the real `segarecomp mod pack`) and a LOCAL fixture server.

The real system-curl transport is exercised against a local HTTPS server (a throwaway certificate made by openssl for this run; no key is stored anywhere)
plus a plain HTTP server that the HTTPS one redirects to. On Linux, and in CI on every host (SEG-144-T001), that section is required: a missing openssl or
curl is a failure, never a silent skip. Elsewhere without openssl only the offline cases run, and the run says so. Nothing leaves this machine.

The same server also drives the opt-in published-catalog smoke command (SEG-144-T007) offline: a good catalog, a tampered artifact and an empty catalog.

usage: launcher_catalog_test.py <launcher_catalog_test> <segarecomp-cli> <source root> <launcher_catalog_smoke>
"""
import hashlib
import http.server
import importlib.util
import json
import os
import pathlib
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading

from launcher_mods_gui_test import synthetic_rom


def serve(routes, context=None):
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            try:
                routes(self)
            except (BrokenPipeError, ConnectionError, ssl.SSLError):
                pass

    class Server(http.server.ThreadingHTTPServer):
        daemon_threads = True

        def handle_error(self, request, client_address):   # the client closing early is what several routes provoke
            pass

    server = Server(("127.0.0.1", 0), Handler)
    if context is not None:
        server.socket = context.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


def reply(handler, body, announced=None, status=200, headers=()):
    handler.send_response(status)
    if announced is not False:
        handler.send_header("Content-Length", str(len(body) if announced is None else announced))
    for name, value in headers:
        handler.send_header(name, value)
    handler.end_headers()
    handler.wfile.write(body)


def main():
    binary, cli, root, smoke = sys.argv[1:5]
    fixtures = pathlib.Path(root) / "tests/fixtures/mod_scenery"
    with tempfile.TemporaryDirectory() as d:
        tmp = pathlib.Path(d)
        rom = synthetic_rom(1)
        (tmp / "game.md").write_bytes(rom)
        digest = hashlib.sha256(rom).hexdigest()

        identities = {}

        def pack(name, make):
            project = tmp / name
            project.mkdir()
            make(project)
            out = tmp / (name + ".segapatch")
            done = subprocess.run([cli, "mod", "pack", str(project), "--out", str(out)], text=True, capture_output=True, timeout=300)
            assert done.returncode == 0, done.stdout + done.stderr
            identities[name] = json.loads(done.stdout)["package_identity"]
            return out

        def native_files(project):
            (project / "src").mkdir()
            shutil.copy(fixtures / "provider.c", project / "src/provider.c")
            (project / "mod.toml").write_bytes((fixtures / "mod.toml").read_bytes().replace(b"@@SHA@@", digest.encode()))

        def data_files(project):
            (project / "edits").mkdir()
            (project / "edits/main.edits").write_bytes(b"fixture u16 0x00001000 0x%02x%02x 0x1234\n" % (rom[0x1000], rom[0x1001]))   # LF on every host
            (project / "mod.toml").write_bytes(('[mod]\nid = "synthetic-data-edit"\nauthor = "segarecomp tests"\nversion = "0.1.0"\nname = "Synthetic data edit"\nlicense = "CC0-1.0"\n\n'
                                              '[target]\nplatform = "genesis"\n\n[[target.revision]]\nlabel = "fixture"\nsha256 = "%s"\n\n[[source]]\nkind = "rom-edit-set"\npath = "edits/main.edits"\n' % digest).encode())

        native, data = pack("native", native_files), pack("data", data_files)
        spec = importlib.util.spec_from_file_location("segapatch", pathlib.Path(root) / "tools/segapatch.py")
        segapatch = importlib.util.module_from_spec(spec)
        sys.dont_write_bytecode = True
        spec.loader.exec_module(segapatch)
        legacy = tmp / "legacy.segapatch"
        segapatch.create(rom, None, legacy, id_="synthetic-legacy", name="Synthetic schema 2", version="1.0.0", native_source=b"int x;\n",
                         native_caps=["frame.work_ram", "frame.vdp", "scenery.words", "overlay.rgba"], author="segarecomp tests", license_="MIT")
        arguments = [binary, str(tmp / "work"), str(native), str(data), str(tmp / "game.md"), str(legacy)]
        servers = []
        openssl, required = shutil.which("openssl"), sys.platform.startswith("linux") or os.environ.get("CI") == "true"
        if openssl:
            key, cert = tmp / "key.pem", tmp / "cert.pem"
            subprocess.run([openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", str(key), "-out", str(cert), "-days", "2", "-subj", "/CN=127.0.0.1",
                            "-addext", "subjectAltName=IP:127.0.0.1"], check=True, capture_output=True, timeout=120)
            body = native.read_bytes()
            catalogs = {}
            inspected_native = json.loads(subprocess.run([cli, "mod", "inspect", "--json", str(native)], check=True, text=True, capture_output=True, timeout=300).stdout)
            plain = serve(lambda h: reply(h, body))
            plain_base = "http://127.0.0.1:%d" % plain.server_address[1]

            asset_name = inspected_native["id"] + ".segapatch"

            def routes(h):
                if h.path in catalogs:
                    reply(h, catalogs[h.path])
                elif h.path == "/repo/releases/download/v1.0.0/" + asset_name:
                    reply(h, native.read_bytes())
                elif h.path == "/repo/releases/download/v1.0.1/" + asset_name:
                    original = native.read_bytes()
                    reply(h, bytes([original[0] ^ 1]) + original[1:])
                elif h.path == "/ok":
                    reply(h, body)
                elif h.path == "/wrong":
                    reply(h, bytes([body[0] ^ 1]) + body[1:])
                elif h.path == "/short":
                    reply(h, body[:-7])
                elif h.path == "/cut":
                    reply(h, body[:len(body) // 2], announced=len(body))
                elif h.path == "/oversized":
                    reply(h, body + b"x" * 4096)
                elif h.path == "/endless":
                    reply(h, body, announced=False)
                    for _ in range(256):
                        h.wfile.write(b"x" * 65536)
                elif h.path == "/forbidden":
                    reply(h, b"no", status=403)
                elif h.path == "/redirect-https":
                    reply(h, b"", status=302, headers=[("Location", "/ok")])
                elif h.path == "/redirect-http":
                    reply(h, b"", status=302, headers=[("Location", plain_base + "/ok")])
                else:
                    reply(h, b"no", status=404)

            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(cert, key)
            secure = serve(routes, context)
            servers = [plain, secure]
            arguments += ["https://127.0.0.1:%d" % secure.server_address[1], str(cert), plain_base]
        elif required:
            print("launcher_catalog_test: openssl is required for the real HTTPS transport section")
            return 1
        else:
            print("launcher_catalog_test: openssl is not available: the real HTTPS transport section did NOT run")
        done = subprocess.run(arguments, text=True, capture_output=True, timeout=600)
        sys.stdout.write(done.stdout + done.stderr)
        smoke_failures = 0
        if openssl:
            base = "https://127.0.0.1:%d" % secure.server_address[1]
            repository = base + "/repo"
            payload = native.read_bytes()
            inspected = inspected_native

            def entry(release):
                return {"id": inspected["id"], "version": inspected["version"], "name": inspected["name"], "platform": "genesis", "source_identity_kind": "cartridge-image-sha256",
                        "bios_requirement": "none", "game": "Synthetic", "game_path": "patches/genesis/synthetic", "source_path": "patches/genesis/synthetic/one", "release": release,
                        "schema_version": 3, "native_abi": 2, "capabilities": inspected["capabilities"], "trust": "trusted-native-source", "executable_code": True, "package_sha256": hashlib.sha256(payload).hexdigest(),
                        "package_size": len(payload), "package_identity": identities["native"], "images": [{"label": "fixture", "sha256": digest}], "license": "MIT",
                        "evidence_tier": "synthetic-only", "gameplay": "None", "supported_scope": "Synthetic fixture", "limitations": ["Synthetic only."],
                        "source_revision": {"repository": repository, "commit": "a" * 40}, "build": {"writer": "test", "writer_ref": "b" * 40, "deterministic": True},
                        "asset": {"name": asset_name, "url": repository + "/releases/download/" + release + "/" + asset_name}}

            for path, entries in (("/catalog.json", [entry("v1.0.0")]), ("/tampered.json", [entry("v1.0.1")]), ("/empty.json", [])):
                catalogs[path] = json.dumps({"catalog_format": 2, "packages": entries}).encode()
            # ADR 0351: a format-3 document whose entry needs a newer Segarecomp than this build: reported as requires_update, still downloaded and verified
            catalogs["/index-3.json"] = json.dumps({"catalog_format": 3, "packages": [dict(entry("v1.0.0"), minimum_product_version="999.0.0")]}).encode()
            scratch = tmp / "scratch"
            scratch.mkdir()
            for path, code, expected in (("/catalog.json", 0, "verified"), ("/index-3.json", 0, "verified"), ("/tampered.json", 1, "digest"), ("/empty.json", 1, None), ("/missing.json", 1, None)):
                run = subprocess.run([smoke, "--product-revision", "test-revision", "--catalog-url", base + path, "--repository", repository, "--ca-file", str(cert)],
                                     text=True, capture_output=True, timeout=300, env=dict(os.environ, TMPDIR=str(scratch), TMP=str(scratch), TEMP=str(scratch)))
                report = json.loads(run.stdout) if run.stdout.strip() else {}
                rows = report.get("packages", [])
                good = run.returncode == code and report.get("ok") is (code == 0) and report.get("product_revision") == "test-revision" and not list(scratch.iterdir())
                if expected is not None:
                    good = good and [r["download"] for r in rows] == [expected] and rows[0]["match"] == (["requires_update"] if path == "/index-3.json" else ["compatible"]) and len(report.get("catalog_sha256", "")) == 64
                else:
                    good = good and not rows and bool(report.get("error"))
                if not good:
                    print("FAIL smoke %s: rc=%s %s %s leftovers=%s" % (path, run.returncode, run.stdout, run.stderr, list(scratch.iterdir())))
                    smoke_failures += 1
            print("launcher_catalog_test: published-catalog smoke command cases ran")
        for server in servers:
            server.shutdown()
        if smoke_failures or ((required or openssl) and "real HTTPS transport section ran" not in done.stdout):
            return 1
        return done.returncode


if __name__ == "__main__":
    sys.exit(main())

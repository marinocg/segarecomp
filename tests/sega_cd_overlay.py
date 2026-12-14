"""The disc overlay of a `mod disc-build` folder (ADR 0363), read independently of the product: the tests materialize the patched copy the build no longer keeps."""
import hashlib
import pathlib
import re
import struct


def read(path):
    """(files [(size, original_sha256, patched_sha256)], ranges [(file, offset, bytes)]) of a well-formed overlay."""
    blob = pathlib.Path(path).read_bytes()
    assert blob[:8] == b"SCDOVL1\0" and hashlib.sha256(blob[:-32]).digest() == blob[-32:], "not a disc overlay: %s" % path
    nfiles, nranges = struct.unpack_from("<II", blob, 8)
    at, files, table, ranges = 16, [], [], []
    for _ in range(nfiles):
        files.append((struct.unpack_from("<Q", blob, at)[0], blob[at + 8:at + 40].hex(), blob[at + 40:at + 72].hex()))
        at += 72
    for _ in range(nranges):
        table.append(struct.unpack_from("<IIQQ", blob, at))
        at += 24
    for index, zero, offset, length in table:
        assert zero == 0
        ranges.append((index, offset, blob[at:at + length]))
        at += length
    assert at + 32 == len(blob)
    return files, ranges


def materialize(build, cue, out):
    """The patched disc image set in `out` (CUE and files), from the original `cue` and `build`'s overlay."""
    cue, out = pathlib.Path(cue), pathlib.Path(out)
    files, ranges = read(pathlib.Path(build) / "disc-overlay.bin")
    names = re.findall(r'^\s*FILE\s+"([^"]+)"', cue.read_text(), re.M)
    assert len(names) == len(files)
    out.mkdir(parents=True, exist_ok=True)
    (out / cue.name).write_bytes(cue.read_bytes())
    for index, (name, (size, original, patched)) in enumerate(zip(names, files)):
        data = bytearray((cue.parent / name).read_bytes())
        assert len(data) == size and hashlib.sha256(data).hexdigest() == original
        for f, offset, value in ranges:
            if f == index:
                data[offset:offset + len(value)] = value
        assert hashlib.sha256(data).hexdigest() == patched
        (out / name).write_bytes(bytes(data))
    return out


def disc_args(build, cue, modded=True):
    """The program's disc arguments: the user's disc, with the build's overlay for the patched program."""
    return ["--disc-dir", str(pathlib.Path(cue).parent)] + (["--disc-overlay", str(pathlib.Path(build) / "disc-overlay.bin")] if modded else [])

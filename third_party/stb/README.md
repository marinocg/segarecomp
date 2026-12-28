# Vendored stb_image.h

Purpose: decodes the launcher's own PNG assets and user-chosen covers. Only `apps/segarecomp-launcher` includes it; nothing is built from this directory.
Source: https://github.com/nothings/stb at commit `f0569113c93ad095470c54bf34a17b36646bbbb`, verbatim (never edit it here).
License: MIT or public domain, at the end of the file. Listed in `packaging/THIRD-PARTY-NOTICES.txt`.

SHA-256, checked when the launcher is configured:

```
594c2fe35d49488b4382dbfaec8f98366defca819d916ac95becf3e75f4200b3  stb_image.h
```

It used to be downloaded at configure time; failed downloads were the most common cause of a failed CI job.

# ADR 0410: Sega CD sub-processor code patches

- Status: Accepted (SEG-175-T004). Amends ADR 0328 and ADR 0361.

## 1. Context

Games that build their sprite table on the sub processor cannot widen their on-screen limits: a `disc-extent-edit` could declare only main-processor code.

## 2. Decision

`code_cpu` may be `sub`. The rules are those of a main patch, judged against the sub processor:

- an extent the build proved for the **other** processor that overlaps the range refuses the patch;
- through the file-first route (ADR 0361) the declared base lies in PRG RAM (`$000000`-`$07FFFF`) or in Word RAM as the sub processor sees it (`$080000`-`$0DFFFF`);
- the patched file is bound only by the sub processor, only at that base; anything else is the typed `patch_binding` refusal;
- the declared processor enters the program identity. Programs without a sub patch keep their identity.

Z80 code, layout-changing patches and symbols of sub-processor code in injected main blocks stay refused. As for a main patch, admission does not show that the patched bytes ever run.

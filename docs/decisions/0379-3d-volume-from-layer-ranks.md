# ADR 0379: 3D Volume: solid layers from the depth rank of every pixel

Accepted. Extends ADR 0377.

## Context

Stereo 3D (ADR 0377) needs glasses. The same knowledge, which layer is in front of which, is enough to make the picture itself look deep on an ordinary display. The risk of such effects is that they move or repaint what
the player has to read: characters no longer stand where the game collides them, and widescreen margins no longer join the picture.

## Decision

- The renderer can answer with a **depth rank** instead of a colour (`GenesisVdpViewShift.ranks`): which of the VDP's six layers won the pixel, in their own order. The viewer renders the finished frame once more in this
  mode, through the same code as the picture itself: the native picture, the one without sprites a provider replaces, and the widescreen surface, with the provider's answers replayed. There is no second description of
  which layer is where, so the ranks cannot disagree with the colours. Nothing is asked of a game, a package or a provider.
- The host (`libs/viewer/src/sv_volume.h`) turns every rank from the near plane on into a slab and draws the slabs far to near with ordinary textured quads on the display's GPU: a soft shadow where the slab's back meets
  what lies behind it, a side wall of darkened copies receding towards a vanishing point in the upper middle of the visible picture, **the layer's own pixels at their own place and colour**, and a light map that is filtered
  at output resolution and rounds the silhouette. No shader is needed, so it works with every backend SDL offers, including the software one.
- The front of every layer stays where the game drew it. Walls and shadows only ever cover layers farther away. Rounded light changes brightness near a silhouette only.
- Overlays of a provider or of the host are in front of everything, keep every pixel and cast a small shadow. A treated widescreen side (Comfort, Borders) has no layers and is flat.
- A single-pixel hole surrounded by one nearer layer belongs to that layer: a dithered cloud is one body, not a thousand pins.
- A frame without ranks (interlace, a composed virtual sprite, a console that offers none) is shown flat, whatever was shown before.
- The interface (`sv_host_set_ranks`, `SV_FX_VOLUME`) is not tied to the Genesis. Off by default; Subtle, Strong, Extreme.

## Consequences

- It combines with Smooth Motion (every in-between picture has its own ranks), Dither Blending, Stereo 3D, the CRT presets and any widescreen package.
- It costs one more render of the frame per presented picture (about 4 ms on one slow 2020s server core at 16:9) and, per layer present, two texture uploads and up to 20 quads. Together with a very high Smooth Motion rate it needs a fast processor; a picture that comes too late is dropped.
- What the console painted into one plane is one slab: a hill drawn on the far plane stays part of the backdrop, and a wall of the near plane drawn as floor and wall together has one front.
- Screenshots and recordings of the guest's own picture are unchanged; the window capture shows the effect.

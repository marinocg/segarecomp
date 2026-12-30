/* segarecomp_mod_canvas.h -- the hardware canvas of the native SDK (ABI 2 minor 9, capability render.canvas, ADR 0418).
 *
 * A mod DESCRIBES a picture: meshes, textures, a camera, a sun, instances and flat elements. The host draws it on the graphics processor in place of the game's own picture, at the resolution, the
 * anti-aliasing and the frame rate the player chose. It is presentation only: nothing here can be read back, so nothing the player chooses or the display does can reach the game.
 *
 * That is why there is no question like "which camera did the player pick?". A mod declares an option (`option`), then describes the picture for EVERY choice, each part under `when`; the host shows the parts of
 * the current choice. The choice can change while the game is paused, and a recording replays the same with any choice.
 *
 * Coordinates are right-handed, Y up, in any unit. Colours are 0..1 as on the screen (sRGB); a light may exceed 1. Triangles are counter-clockwise from their front.
 * Every call works in the `render` phase only. A call returns a SegaModStatus, and any but SEGA_MOD_OK is a fault of the callback, as everywhere in the SDK. */
#ifndef SEGARECOMP_MOD_CANVAS_H
#define SEGARECOMP_MOD_CANVAS_H

#include <stdint.h>

/* Bounds. Exceeding one is SEGA_MOD_E_BUDGET. */
#define SEGA_MOD_CANVAS_MESHES 1024U          /* mesh ids are 1..this */
#define SEGA_MOD_CANVAS_TEXTURES 256U         /* texture ids are 1..this */
#define SEGA_MOD_CANVAS_TEXTURE_SIDE 2048U
#define SEGA_MOD_CANVAS_MESH_VERTICES 262144U
#define SEGA_MOD_CANVAS_MESH_INDICES 786432U
#define SEGA_MOD_CANVAS_RESOURCE_BYTES (256U * 1024U * 1024U) /* meshes and textures held together */
#define SEGA_MOD_CANVAS_INSTANCES 32768U      /* one callback */
#define SEGA_MOD_CANVAS_DRAWS 4096U
#define SEGA_MOD_CANVAS_QUADS 4096U           /* text counts one a character */
#define SEGA_MOD_CANVAS_LAMPS 64U             /* described; the 16 nearest the camera are lit */
#define SEGA_MOD_CANVAS_VIEWS 32U             /* cameras, and environments, for all choices together */
#define SEGA_MOD_CANVAS_OPTIONS 8U            /* option ids are 1..this */
#define SEGA_MOD_CANVAS_CHOICES 8U
#define SEGA_MOD_CANVAS_REACH 1.0e6f          /* no number may exceed this in either direction, or be NaN */

typedef struct SegaModCanvasVertex {
  float position[3];
  float normal[3];
  float uv[2];
  uint8_t color[4]; /* multiplies the texture and the instance; bake ambient occlusion in here */
} SegaModCanvasVertex;

/* mesh() flags */
#define SEGA_MOD_CANVAS_MORPH 1U /* the next revision with as many vertices is the same surface moved: Smooth Motion shows it moving (a road, water, a flag) */

typedef struct SegaModCanvasInstance {
  float transform[12]; /* three rows of (x, y, z, translation) */
  float color[4];      /* multiplies; [3] is the opacity of a BLEND draw */
  float glow;          /* its own light: 0 none, 1 as bright as white paper in the sun, more blooms */
  float gloss;         /* 0 matt .. 1 polished: reflects the sky, and the scene where the draw has MIRROR */
  float reserved;      /* 0 */
  uint32_t id;         /* non-zero: the same thing as the instance with this id in the previous picture, so Smooth Motion moves it from there; 0 = it does not move, or jumped */
} SegaModCanvasInstance;

/* draw() flags */
#define SEGA_MOD_CANVAS_BLEND 1U          /* transparent; drawn after everything opaque, in the order submitted */
#define SEGA_MOD_CANVAS_ADD 2U            /* adds its light (sparks, beams); as BLEND */
#define SEGA_MOD_CANVAS_UNLIT 4U          /* no sun, lamps or shadow on it */
#define SEGA_MOD_CANVAS_DOUBLE_SIDED 8U
#define SEGA_MOD_CANVAS_NO_SHADOW 16U     /* casts none */
#define SEGA_MOD_CANVAS_NEAREST 32U       /* square texels */
#define SEGA_MOD_CANVAS_CUTOUT 64U        /* texels less than half opaque are holes */
#define SEGA_MOD_CANVAS_BILLBOARD 128U    /* always faces the camera (the transform gives place and size) */
#define SEGA_MOD_CANVAS_MIRROR 256U       /* a flat reflecting surface at the environment's mirror_height (wet road, water) */
#define SEGA_MOD_CANVAS_SKY 512U          /* the mod's own sky: goes with the camera, stands behind everything (a radius of 1 is enough), knows no sun, fog, shadow or bloom, and is shown in the very colours given */

typedef struct SegaModCanvasCamera {
  float eye[3], target[3], up[3];
  float pivot[3];      /* what the player's photo mode turns around */
  float fov_y;         /* degrees, 10..120; the picture is as wide as the window */
  float near_z, far_z;
  uint32_t id;         /* a change of id is a cut: Smooth Motion does not glide between the two */
} SegaModCanvasCamera;

typedef struct SegaModCanvasEnvironment {
  float sun_direction[3]; /* towards the sun or moon */
  float sun_color[3];     /* times its strength */
  float sky_top[3], sky_horizon[3], ground[3]; /* also the light from above and below */
  float ambient;          /* strength of that light, about 1 */
  float fog_density;      /* 0 none; per unit of distance; the colour is the sky's behind it */
  float fog_start;
  float sun_size;         /* apparent radius in degrees; 0 hides the disc */
  float stars, clouds;    /* 0..1 */
  float time;             /* seconds; moves clouds and the ripples of a MIRROR surface. Take it from the frame counter */
  float exposure;         /* about 1 */
  float bloom;            /* 0..1 */
  float shadow_radius;    /* how far around the camera's pivot shadows are drawn sharply */
  float mirror_height;    /* the Y of MIRROR surfaces */
  float ripple;           /* 0 a mirror .. 1 choppy water */
  float sky_turn;         /* radians; turns the clouds and stars around the viewer, for a view that stays while the world bends */
} SegaModCanvasEnvironment;

typedef struct SegaModCanvasLamp {
  float position[3];
  float range;
  float color[3];
  float cone;          /* half angle in degrees; 0 = in every direction */
  float direction[3];
  float reserved;      /* 0 */
} SegaModCanvasLamp;

/* Flat elements: the picture is 224 units high whatever its size, and x counts from the anchor, to the right. */
#define SEGA_MOD_CANVAS_LEFT 0U
#define SEGA_MOD_CANVAS_CENTER 1U
#define SEGA_MOD_CANVAS_RIGHT 2U
#define SEGA_MOD_CANVAS_TOP 0U
#define SEGA_MOD_CANVAS_MIDDLE 4U
#define SEGA_MOD_CANVAS_BOTTOM 8U
#define SEGA_MOD_CANVAS_FULL 16U            /* a quad: over the whole picture; x, y, w and h are ignored */

#define SEGA_MOD_CANVAS_GAME 0xFFFFFFFFU    /* the texture id of the game's own picture as it is this frame: a screen in the world, a mirror, or its HUD cut out */

typedef struct SegaModCanvasQuad {
  float x, y, w, h;
  float uv[4];         /* left, top, right, bottom: 0..1 */
  uint8_t color[4];    /* multiplies the texture; [3] is the opacity */
  uint32_t texture;    /* 0 = plain colour */
  uint32_t anchor;
  float radius;        /* rounded corners, in units */
} SegaModCanvasQuad;

/* when() options that are the host's: how much the player wants drawn. Choices: 1 = low, 2 = medium, 4 = high. */
#define SEGA_MOD_CANVAS_DETAIL 0x100U

typedef struct SegaModCanvasApi {
  uint32_t size; /* the host's sizeof; a provider reads only what it covers */
  uint32_t reserved;

  /* Things that stay. `revision` is the mod's own number for the content, never 0; giving an id again replaces it. The host copies the data. Ask `revision_of` before making expensive content: it is 0 for what the
   * host does not hold, which is also so after a saved state was loaded into a new session. kind: 0 mesh, 1 texture. */
  uint32_t (*revision_of)(uint32_t kind, uint32_t id);
  int (*mesh)(uint32_t id, uint32_t revision, const SegaModCanvasVertex *vertices, uint32_t vertex_count, const uint32_t *indices, uint32_t index_count, uint32_t flags);
  int (*texture)(uint32_t id, uint32_t revision, uint32_t width, uint32_t height, const uint8_t *rgba);

  /* An option of the player's menu, saved with the game: `choices` are 2..8 names separated by '\n'; `initial` counts from 0. Declare it in every callback (it costs nothing). Option 1 also has a button (F4, left
   * stick click): make it the camera. */
  int (*option)(uint32_t id, const char *label, const char *choices, uint32_t initial);

  /* What follows belongs only to those choices (bit 0 = the first) of the option. Conditions on different options hold together (night AND rain); a new one on the same option replaces it, choices 0 lifts it, and
   * 0, 0 lifts them all. In effect until the end of the callback. */
  int (*when)(uint32_t option, uint32_t choices);

  /* This callback describes a picture. Without it the game's own picture is shown: leave it out in menus and scenes the mod does not draw; the host moves softly between the two. */
  int (*show)(void);
  int (*camera)(const SegaModCanvasCamera *camera);                /* the last one that applies is used; needed */
  int (*environment)(const SegaModCanvasEnvironment *environment); /* likewise; needed */
  int (*lamp)(const SegaModCanvasLamp *lamp);
  int (*draw)(uint32_t mesh, uint32_t texture, uint32_t flags, const SegaModCanvasInstance *instances, uint32_t count); /* texture 0 = none */
  int (*quad)(const SegaModCanvasQuad *quads, uint32_t count);      /* in order, over the scene */
  int (*text)(float x, float y, float height, uint32_t anchor, uint32_t rgba, const char *ascii, uint32_t len); /* the host's font; the anchor also aligns the text to x; rgba = 0xRRGGBBAA */
  void *reserved_calls[8]; /* NULL */
} SegaModCanvasApi;

#endif /* SEGARECOMP_MOD_CANVAS_H */

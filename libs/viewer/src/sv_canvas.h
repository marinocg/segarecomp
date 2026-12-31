#ifndef SEGARECOMP_VIEWER_SV_CANVAS_H
#define SEGARECOMP_VIEWER_SV_CANVAS_H

/* ADR 0419: draws what a mod described (sv_canvas_store.h) with SDL_GPU. It knows no console, no menu and no window: a store, a device and a Look give one finished picture. */
#include <SDL3/SDL.h>

#include "sv_canvas_store.h"

typedef struct SvCanvas SvCanvas;

typedef struct SvCanvasLook {
  int width, height;       /* of the finished picture */
  int lines;               /* the scene is drawn this many lines high and enlarged; 0 = as high as the picture */
  int multisample;         /* 1 = four samples an edge */
  int supersample;         /* 1 = and four whole pixels to one */
  int shadows;             /* 0 none .. 3 */
  int reflections;         /* 0 none .. 2 */
  int detail;              /* 0 .. 2: the choice of SEGA_MOD_CANVAS_DETAIL */
  int style;               /* 0 natural, 1 vivid, 2 the console's colours */
  float glow, field;       /* factors of the mod's bloom and of its field of view */
  int choice[SEGA_MOD_CANVAS_OPTIONS + 1U];   /* of each option, from 0 */
  int flats;               /* 0 leaves the flat elements out */
  float phase;             /* 1 = the newest scene, 0 = the one before it, between: on the way */
  int orbit;               /* the photo mode's camera: turned about the pivot by yaw and pitch (radians), `zoom` times as far away, then moved along its own axes by pan (in distances to the pivot) */
  float yaw, pitch, zoom, pan[2];
  const uint8_t *game; int game_w, game_h; uint64_t game_serial;   /* the game's own picture, RGB24 */
} SvCanvasLook;

SvCanvas *sv_canvas_open(SDL_GPUDevice *device);
void sv_canvas_close(SvCanvas *canvas);
/* Draws and submits. The texture is the canvas's own, holds until the next call, and is NULL when nothing could be drawn. */
SDL_GPUTexture *sv_canvas_draw(SvCanvas *canvas, const SvCanvasStore *store, const SvCanvasLook *look);
const char *sv_canvas_error(const SvCanvas *canvas);
/* What the last drawing took: triangles and draw calls of all passes. */
void sv_canvas_cost(const SvCanvas *canvas, unsigned *triangles, unsigned *calls);
int sv_canvas_applies(SvCanvasWhen when, const SvCanvasLook *look);
int sv_canvas_has_camera(const SvCanvasStore *store, const SvCanvasLook *look);

#endif

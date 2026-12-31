#ifndef SEGARECOMP_VIEWER_SV_CANVAS_STORE_H
#define SEGARECOMP_VIEWER_SV_CANVAS_STORE_H

/* ADR 0419: what a mod described through render.canvas, as the recorder of the running console keeps it (sv_canvas_record.hpp) and the shared viewer draws it (sv_canvas.c). Plain data, no SDL.
 * Everything in it was checked by the recorder: finite numbers inside SEGA_MOD_CANVAS_REACH, indices inside their mesh, ids and counts inside the bounds. */
#include <stddef.h>
#include <stdint.h>

#include "../../../platforms/sdk/segarecomp_mod_canvas.h"

typedef struct SvCanvasWhen { uint8_t choices[SEGA_MOD_CANVAS_OPTIONS + 1U]; uint8_t reserved[3]; } SvCanvasWhen;   /* the choices of each option it belongs to, 0 = all of them; [0] is the player's detail */
typedef struct SvCanvasDraw { SvCanvasWhen when; uint32_t mesh, texture, flags, first, count; } SvCanvasDraw;
typedef struct SvCanvasView { SvCanvasWhen when; SegaModCanvasCamera camera; } SvCanvasView;
typedef struct SvCanvasSurroundings { SvCanvasWhen when; SegaModCanvasEnvironment environment; } SvCanvasSurroundings;
typedef struct SvCanvasLight { SvCanvasWhen when; SegaModCanvasLamp lamp; } SvCanvasLight;
typedef struct SvCanvasFlat { SvCanvasWhen when; SegaModCanvasQuad quad; uint32_t glyph; } SvCanvasFlat;   /* glyph != 0: that character of the viewer's heading font fills it, `quad.texture` unused */

typedef struct SvCanvasScene {
  uint64_t serial;             /* counts the scenes of a session; 0 = none yet */
  const SvCanvasView *views; uint32_t view_count;
  const SvCanvasSurroundings *surroundings; uint32_t surroundings_count;
  const SvCanvasLight *lamps; uint32_t lamp_count;
  const SvCanvasDraw *draws; uint32_t draw_count;
  const SegaModCanvasInstance *instances; uint32_t instance_count;
  const SvCanvasFlat *flats; uint32_t flat_count;
} SvCanvasScene;

typedef struct SvCanvasMesh {
  uint32_t revision, flags, vertex_count, index_count;   /* revision 0 = none */
  uint64_t made;                                          /* the scene it was given with */
  const SegaModCanvasVertex *vertices, *before;           /* `before`: the previous revision of a MORPH mesh with as many vertices, else NULL */
  const uint32_t *indices;
  uint64_t indices_made;                                  /* changes when the indices do: a road that only moves uploads vertices alone */
  float center[3], radius;
} SvCanvasMesh;
typedef struct SvCanvasTexture { uint32_t revision, width, height; const uint8_t *rgba; uint64_t made; } SvCanvasTexture;
typedef struct SvCanvasOption { uint32_t choice_count, initial; char label[32]; char choice[SEGA_MOD_CANVAS_CHOICES][24]; } SvCanvasOption;   /* choice_count 0 = not declared */

typedef struct SvCanvasStore {
  int visible;                                /* the last render callback showed a picture */
  SvCanvasScene scene, before;                /* the newest, and the one shown before it */
  SvCanvasMesh mesh[SEGA_MOD_CANVAS_MESHES + 1U];
  SvCanvasTexture texture[SEGA_MOD_CANVAS_TEXTURES + 1U];
  SvCanvasOption option[SEGA_MOD_CANVAS_OPTIONS + 1U];
} SvCanvasStore;

#endif

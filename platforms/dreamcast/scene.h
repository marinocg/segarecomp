#ifndef SEGARECOMP_DREAMCAST_SCENE_H
#define SEGARECOMP_DREAMCAST_SCENE_H
// One render of the PowerVR2 as data: everything a renderer needs, so that it can be drawn at any later time and by something other
// than raster.c (ADR 0432). Never changed once made. All of this belongs to the machine's thread; only raster.c reads scenes on others.
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct { float x, y, z, u, v; float base[4], offset[4]; } dc_vertex;  // z is 1 / depth. Colours a r g b, 0 to 1 but not yet limited

typedef struct dc_texture {
  uint64_t id;             // another number, another picture; never 0
  uint32_t width, height;
  uint32_t *texels;        // 0xAARRGGBB
  int holders;
} dc_texture;

typedef struct {
  uint32_t isp, tsp;       // the chip's own words: how depth is compared; blending, filtering and how the texture is used
  uint8_t list, textured, offset, gouraud;  // list: 0 solid, 2 translucent, 4 with holes
  uint32_t first, count;   // vertices, three to a triangle
  int clip[4];             // x0 y0 x1 y1: inside only
  const dc_texture *texture;
} dc_polygon;

// Where the picture goes in video memory. Two equal ones cover each other.
typedef struct {
  uint32_t base, stride, control;  // a 32-bit path address, or a texture's; bytes a line; FB_W_CTRL
  int to_texture;
  int x0, y0, x1, y1;              // the last dots still written
  int across, down;                // scene dots for one that is stored
} dc_target;

typedef struct dc_scene {
  uint64_t serial;
  int width, height;
  int sorted;              // translucent triangles are drawn far to near whatever their order
  float reference;         // the alpha that list 4 needs
  float far;               // the depth behind everything
  dc_vertex back[3];       // the plane behind everything; its colour is the last one's
  dc_polygon back_polygon;
  dc_vertex *vertices;
  size_t vertex_count, vertex_capacity;
  dc_polygon *polygons;
  size_t polygon_count, polygon_capacity;
  const dc_texture **textures;  // each once; the scene holds them
  size_t texture_count, texture_capacity;
  dc_target target;
  int holders;
  struct dc_scene *next;   // unused ones
} dc_scene;

void dc_scene_hold(const dc_scene *scene);
void dc_scene_release(const dc_scene *scene);

// What the display takes of a picture: lines from `line` on, one in `step`, in stored dots.
typedef struct { int line, step, width, height; } dc_part;
// The render whose picture is on display, if that is what is there: nothing else wrote into it, and it is not drawn over in parts.
const dc_scene *dc_scene_shown(dc_part *part);

// Draws now what a later look would have to wait for. Without this a picture is drawn when somebody looks at it, or never.
extern int dc_draw_ahead;
// Runs job(argument, 0) to job(argument, count - 1) on other threads; the second waits for them. Null: on this one.
extern void (*dc_work)(void (*job)(void *, unsigned), void *argument, unsigned count);
extern void (*dc_work_wait)(void);

// raster.c, the software renderer: starts to draw, and waits for it. The picture is one word a stored dot, in the target's own format.
enum { DC_MAX_WIDTH = 1280, DC_MAX_HEIGHT = 1024 };
void dc_raster_start(const dc_scene *scene);
const uint32_t *dc_raster_finish(void);  // DC_MAX_WIDTH to a line
#ifdef __cplusplus
}
#endif
#endif

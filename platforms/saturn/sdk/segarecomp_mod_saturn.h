/* segarecomp_mod_saturn.h -- ABI 2 Saturn feature table (docs/architecture/native-sdk-abi-2.md section 3; ADR 0403). EXPERIMENTAL.
 *
 * Phases reset, frame-begin, input, post-input, frame-end and render run where a field of the picture starts: both SH-2 are stopped between instructions and a callback takes no guest time.
 * Order: frame-end(N), render(N), frame-begin(N+1), [the pads of the field are applied], input(N+1), post-input(N+1). There are no function hooks.
 *
 * Guest memory: `host->read` / `host->write` with a SegaSaturnSpace, width 1, 2 or 4 BYTES, BIG-ENDIAN, 2 and 4 byte accesses even-aligned, inside a manifest-declared range. A write also reaches
 * the copies the two processors hold in their caches.
 *
 * Input: `host->input_get` / `host->input_set`, ports 1 and 2, the bits SEGA_SATURN_BUTTON_*.
 *
 * The drawing list (`drawing`, capabilities drawing.read and drawing.edit): the sprites and polygons of the picture, in the order they are drawn, as the video chip was asked for them. An edit
 * changes what the hardware renderer shows and nothing in the game: the software renderer draws the list as it is. Calls are legal only inside `render`. */
#ifndef SEGARECOMP_MOD_SATURN_H
#define SEGARECOMP_MOD_SATURN_H

#include <segarecomp_mod.h>

#define SEGA_MOD_PLATFORM SEGA_MOD_PLATFORM_SATURN
#if defined(SEGA_MOD_TARGET_PLATFORM) && (SEGA_MOD_TARGET_PLATFORM != SEGA_MOD_PLATFORM_ID_SATURN)
#error "E_ABI_PLATFORM: this provider includes the Saturn header but the target platform is different"
#endif

typedef enum SegaSaturnSpace {
  SEGA_SATURN_SPACE_HIGH_RAM = 1, /* "sh2.high_ram": 1 MiB, the program's 0x06000000 */
  SEGA_SATURN_SPACE_LOW_RAM       /* "sh2.low_ram": 1 MiB, the program's 0x00200000 */
} SegaSaturnSpace;

#define SEGA_SATURN_RAM_BYTES 1048576U

#define SEGA_SATURN_BUTTON_UP 0x1000U
#define SEGA_SATURN_BUTTON_DOWN 0x2000U
#define SEGA_SATURN_BUTTON_LEFT 0x4000U
#define SEGA_SATURN_BUTTON_RIGHT 0x8000U
#define SEGA_SATURN_BUTTON_B 0x0100U
#define SEGA_SATURN_BUTTON_C 0x0200U
#define SEGA_SATURN_BUTTON_A 0x0400U
#define SEGA_SATURN_BUTTON_START 0x0800U
#define SEGA_SATURN_BUTTON_L 0x0008U
#define SEGA_SATURN_BUTTON_Z 0x0010U
#define SEGA_SATURN_BUTTON_Y 0x0020U
#define SEGA_SATURN_BUTTON_X 0x0040U
#define SEGA_SATURN_BUTTON_R 0x0080U

#define SEGA_SATURN_SPRITE_TEXTURED 1U /* a sprite; else a plain polygon or a line */
#define SEGA_SATURN_SPRITE_SHADED 16U  /* a colour at each corner (Gouraud) */
#define SEGA_SATURN_SPRITE_LINE 32U    /* corners 0 and 1 only */
#define SEGA_SATURN_SPRITE_POLYGON 64U /* four free corners */

/* One entry of the list. Corners are dots of the picture, from the top left one round clockwise as the texture lies; they may lie outside the picture. */
typedef struct SegaSaturnSprite {
  int32_t x[4], y[4];
  uint32_t flags;         /* SEGA_SATURN_SPRITE_* */
  uint32_t source;        /* the texture's place in VDP1 memory, bytes */
  uint32_t width, height; /* of the texture */
  uint32_t color, mode;   /* the command's words as they are: CMDCOLR, CMDPMOD */
  uint32_t address;       /* the command's own place in VDP1 memory */
  uint32_t reserved[4];
} SegaSaturnSprite;

typedef enum SegaSaturnPin {
  SEGA_SATURN_PIN_NONE = 0,
  SEGA_SATURN_PIN_LEFT = 1, /* in widescreen it keeps its distance to the left edge of the window */
  SEGA_SATURN_PIN_RIGHT = 2
} SegaSaturnPin;

typedef struct SegaSaturnDrawingApi {
  uint32_t size; /* the host's sizeof */
  /* How many sprites the list holds. 0 while the game shows the list of the field before again: the edits of that one stay. */
  uint32_t (*count)(void);
  int (*get)(uint32_t index, SegaSaturnSprite *out);
  /* Edits (drawing.edit). The last pin of a sprite wins; moves add up. */
  int (*hide)(uint32_t index);
  int (*move)(uint32_t index, int32_t dx, int32_t dy); /* dots, each -4096 to 4096 */
  int (*pin)(uint32_t index, uint32_t pin);
  /* Draws an image of the package instead of the sprite's texture, stretched over its corners. `path` is an image asset the manifest declares. Transparent where its alpha is below 128. What the game
   * does to the sprite (half transparency, shade, priority) it does to the image. */
  int (*image)(uint32_t index, const char *path);
  void *reserved[4]; /* NULL */
} SegaSaturnDrawingApi;

/* The discs of the game (ADR 0433; ABI minor 10, capability disc.change). */
typedef struct SegaSaturnDiscApi {
  uint32_t size;            /* the host's sizeof */
  uint32_t (*number)(void); /* the disc in the drive, from 1 */
  uint32_t (*count)(void);  /* how many the program was built with */
  /* Another disc: after this callback the console is switched off, disc `number` is put in and it is switched on again. Backup RAM and the console's settings stay, and so does what the mod holds;
   * its `reset` phase runs again. Legal inside frame-begin, post-input and frame-end. */
  int (*change)(uint32_t number);
  void *reserved[4]; /* NULL */
} SegaSaturnDiscApi;

typedef struct SegaSaturnFeatures {
  uint32_t size;                    /* the host's sizeof */
  uint8_t disc_identity[32];        /* SHA-256 of the data track, read only */
  uint32_t picture_width, picture_height; /* of the field that ended, dots */
  const SegaSaturnDrawingApi *drawing;    /* non-NULL exactly when drawing.read was granted; its edits need drawing.edit */
  const SegaSaturnDiscApi *disc;          /* non-NULL exactly when disc.change was granted (ABI minor 10; NULL before) */
  void *reserved[7];                      /* NULL */
} SegaSaturnFeatures;

#endif /* SEGARECOMP_MOD_SATURN_H */

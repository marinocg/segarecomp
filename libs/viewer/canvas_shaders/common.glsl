// Where SDL_GPU expects a shader's resources: SPIR-V in fixed sets by kind, MSL in rows by kind.
#ifdef METAL
#define IMAGE(n) layout(binding = n) uniform
#define UNIFORMS(n) layout(std140, binding = n) uniform
#else
#define IMAGE(n) layout(set = STAGE_SET, binding = n) uniform
#define UNIFORMS(n) layout(std140, set = STAGE_SET + 1, binding = n) uniform
#endif

#define F_BLEND 1u
#define F_UNLIT 4u
#define F_DOUBLE 8u
#define F_NEAREST 32u
#define F_CUTOUT 64u
#define F_BILLBOARD 128u
#define F_MIRROR 256u
#define F_SKY 512u

// Scene in sv_canvas.c. Colours are linear here.
#define SCENE \
  mat4 view_projection; \
  mat4 shadow[2]; \
  vec4 eye;        /* w: time */ \
  vec4 sun;        /* direction; w: ambient */ \
  vec4 sun_color;  /* w: cosine of the disc's radius, 2 = none */ \
  vec4 top;        /* w: stars */ \
  vec4 horizon;    /* w: clouds */ \
  vec4 ground;     /* w: fog density */ \
  vec4 right;      /* camera; w: fog start */ \
  vec4 up;         /* w: mirror height */ \
  vec4 forward;    /* w: ripple */ \
  vec4 shade;      /* shadow: texel, samples (0 = off), first radius; w: clip below the mirror height (1) */ \
  vec4 screen;     /* 1 / target width, 1 / height; reflections on; lamp count */ \
  vec4 turn;       /* the sky's: cosine, sine */ \
  vec4 lamp_place[16]; /* w: range */ \
  vec4 lamp_color[16]; /* w: cosine of the cone, -2 = all round */ \
  vec4 lamp_way[16];

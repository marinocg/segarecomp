// Where SDL_GPU expects a shader's resources: SPIR-V in fixed sets by kind; MSL in one row of
// buffers, uniforms first, and one of textures. `tools/saturn_shaders.py` builds both.
#ifdef METAL
#define READ_IMAGE(n, format, type, name) layout(binding = n, format) uniform readonly type name
#define READ_WORDS(n, block, name) layout(std430, binding = UNIFORM_COUNT + n - IMAGE_COUNT) readonly buffer block { uint words[]; } name
#define UNIFORMS(n) layout(std140, binding = n) uniform
#else
#define READ_IMAGE(n, format, type, name) layout(set = STAGE_SET, binding = n, format) uniform readonly type name
#define READ_WORDS(n, block, name) layout(std430, set = STAGE_SET, binding = n) readonly buffer block { uint words[]; } name
#define UNIFORMS(n) layout(std140, set = STAGE_SET + 1, binding = n) uniform
#endif

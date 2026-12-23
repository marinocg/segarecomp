// SEG-148-T015: the ONE render-output adapter of a scheduled ABI 2 provider whose video is the Genesis VDP. It was extracted unchanged from the Genesis scheduled-mod host (mod_capture.cpp) so the Sega CD
// mod host (platforms/sega-cd/mod/scd_mod_render.cpp) presents a provider's output through exactly the same code: the typed render API (SegaGenesisRenderApi), the per-callback staging and the atomic
// commit of a callback that did not fault, the frame binding of windows / placement / refusals / game-art sprites, the exact-frame route (ADR 0320) and the ABI 1 compatibility table
// (GenesisNativeCompat: prepare / scenery_word / hud) the ONE raster frame producer (genesis_vdp_produce_extension) consumes.
//
// What differs between the platforms is only the scheduler the adapter is bound to, and it is passed in as a Binding of plain functions: whether a render callback of the drawing mod is running, how a
// violation faults it, which capabilities it holds, whether it is still usable, the exact-frame runner, the frame epoch of the ordinary route, the render callback's work-RAM copy and the presentation
// target (for the presented margin). There is no platform branch in this file. Header-only, like mod_scenery_window.hpp and luau_hud_pack.hpp, so every program that links the overlay rules
// (luau_api.cpp) can include it without another compile unit; a process has ONE drawing mod and therefore one adapter state (the ABI 2 render functions carry no context pointer).
#pragma once

#include "segarecomp/luau_api.hpp"
#include "luau_hud_pack.hpp"
#include "mod_scenery_window.hpp"

extern "C" {   // segarecomp_mod.h declares the C entry symbol without its own linkage block
#include "frame_extension.h"   // GenesisFrameExtension, GenesisNativeCompat, GenesisCompat* (native_compat.h), genesis_native_compat_host
#include <segarecomp_mod_genesis_vdp.h>
}

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace segarecomp::render_adapter {

constexpr std::size_t kWorkRamBytes = 65536U;   // the main processor's work RAM on both platforms (GENESIS_COMPAT_RAM_BYTES)

// The producer's data of one frame, handed to the platform's exact-frame runner, which copies it into scheduler-owned buffers (nothing is retained). `vram_frame_start` is decided by the platform.
struct ExactFrame {
  const std::uint8_t *work_ram = nullptr;
  const std::uint8_t *vram = nullptr;
  const SegaGenesisFrameLine *lines = nullptr;
  std::uint32_t line_count = 0, width = 0, height = 0, side = 0, requested = 0;
};

// The last committed render output, whichever route produced it.
struct RenderView {
  const std::vector<luau::OverlayOp> *ops = nullptr;
  const std::vector<luau::OverlayLayerDecl> *layers = nullptr;
  const std::string *scene = nullptr;
  const luau::SpriteSubmission *sprites = nullptr;
  const GenesisVirtualSpriteSet *set = nullptr;   // SEG-140-T010: the native route's submission, already in the shared transport (null for a script route and when none was submitted)
  int fallback_x = 0, fallback_y = 0;             // SEG-152-T005: the fixed overlay's ABI 1 fallback position (native route only)
  std::uint32_t declined = 0, decline_reason = 0; // SEG-152-T006: the non-fault decline of the committed callback (native route only)
};

// The scheduler of the drawing mod, as the adapter needs it. Every member is set by the platform's attach.
struct Binding {
  bool (*in_render)() = nullptr;                                  // a `render` callback of the drawing mod is running
  void (*fault)(const char *cause) = nullptr;                     // faults the running callback with a stable cause (the scheduler discards its output and disables the mod)
  bool (*granted)(unsigned capability) = nullptr;
  bool (*callback_ok)() = nullptr;                                // after the provider returned: no violation and no reported cause
  bool (*usable)() = nullptr;                                     // attached, not faulted, not disabled
  bool (*exact)() = nullptr;                                      // an exact-frame provider (it REQUIRED frame.vdp)
  int (*present)(const ExactFrame &frame) = nullptr;             // runs the exact-frame render callback; 1 = it ran and did not fault
  bool (*epoch_current)(std::uint64_t committed_frame) = nullptr; // ordinary route: the callback of guest frame `committed_frame` describes the frame being produced now
  const std::uint8_t *(*render_copy)() = nullptr;                 // the work-RAM copy the running render callback reads (kWorkRamBytes), NULL when it has none
  const GenesisFrameExtension *(*target)() = nullptr;             // the presentation target whose published result gives the presented margin (NULL = none)
  bool (*script_view)(RenderView &out) = nullptr;                 // optional: a script provider's committed output (the Genesis Luau route); false = the native route
};

// What `prepare` accepted for the frame being produced, read back by `scenery_word` and `hud` of the same frame.
struct Presented {
  luau::OverlayImage image;
  luau::RasterizedLayers layers;
  luau::SpriteSubmission sprites;                  // SEG-140-T008: the virtual sprites committed by the last successful render callback (script route)
  const GenesisVirtualSpriteSet *set = nullptr;    // SEG-140-T010: the native route's committed set (owned by the adapter, valid until the next render callback)
  int fallback_x = 0, fallback_y = 0;
  bool fixed = false, have = false, have_sprites = false, have_set = false, scenery = false, left_ok = false;
  // SEG-148-T015 (view_bound): the components bound to the view the callback declared, and whether a cell of the served scenery went unanswered during production (the view is then withdrawn after all)
  std::uint32_t bound = 0;
  bool scenery_failed = false;
};

using SceneryWindow = scenery::Window;

struct State {
  Binding bind;
  void (*phase_entry)(void *, const SegaModHost *) = nullptr;   // the provider's own `phase`
  luau::Output staged, visible;   // the render callback in flight / the last committed render output
  int target = 0;
  // SEG-140-T010: the typed virtual_sprites feature submits a whole GenesisVirtualSpriteSet; staged during the callback, committed with the overlay when it did not fault
  std::unique_ptr<GenesisVirtualSpriteSet> staged_set, visible_set;
  bool have_staged_set = false, have_visible_set = false;
  // W04 gap B: the epoch of the committed virtual-sprite set. A set that depicts the game's own art (GAME_STATE_VERIFIED) is bound to the guest frame whose end-of-frame work-RAM copy the render callback ran
  // against, and is served only for the frame that callback describes (Binding::epoch_current) when the snapshot that frame's producer sees is byte-identical (FNV-1a 64) to that copy.
  std::uint64_t visible_set_frame = 0, visible_set_digest = 0;
  bool visible_set_digest_valid = false;
  // SEG-140-T011 (ADR 0309/0313): up to two name-table windows per plane, staged during the render callback, committed with it, bound to the one frame it was rendered for.
  SceneryWindow staged_scenery[2][2], visible_scenery[2][2];
  scenery::RowMask staged_row_mask[2], visible_row_mask[2];       // SEG-152-T007
  scenery::RowMask staged_approximate[2], visible_approximate[2]; // SEG-148-T019
  bool staged_approximate_submitted[2] = {false, false};
  scenery::RowOrigin staged_row_origin[2], visible_row_origin[2]; // SEG-152-T017
  bool staged_row_origin_submitted[2] = {false, false};
  bool staged_row_mask_submitted[2] = {false, false};   // at most one submission per plane per callback
  std::uint64_t visible_scenery_frame = 0;   // the guest frame whose render callback committed `visible_scenery` (and the ADR 0315 placement below: they are committed together)
  bool exact_served = false;     // ADR 0320: the committed output was produced by THIS prepare() call (an exact-frame provider); it is never carried to another frame
  std::uint32_t exact_side = 0;  // the per-side margin of the frame an exact-frame callback is running for (== SegaGenesisFrameView::side, so view_margin and the view agree)
  bool exact_running = false;
  // ADR 0315: the frame-bound asymmetric placement. `margin` is the per-side margin the provider saw when it chose `left_px`; -1 = none declared.
  std::int64_t staged_left_px = -1, visible_left_px = -1;
  std::uint32_t staged_left_margin = 0, visible_left_margin = 0;
  // SEG-148-T015 (ABI minor 7, view_bound): HUD / SPRITES components laid out for the callback's declared view, committed with it; withdrawn whenever the host withdraws that view for the frame.
  std::uint32_t staged_bound = 0, visible_bound = 0;
  // SEG-148-T015 (ADR 0360): the game sprite-table entries the callback asked to leave out of the presented picture (bit per entry), committed with its output.
  std::uint8_t staged_suppress[GENESIS_SPRITE_SUPPRESS_BYTES] = {}, visible_suppress[GENESIS_SPRITE_SUPPRESS_BYTES] = {};
  GenesisVdpColumnScroll staged_columns = {}, visible_columns = {};   // ADR 0380
  bool staged_columns_submitted[2] = {false, false};
  Presented p;
};

inline State &state() {
  static State s;
  return s;
}

// Binds the adapter to the drawing mod's scheduler and forgets every earlier output (one attach per process; a re-attach in a test starts from nothing).
inline void bind(const Binding &binding, void (*phase_entry)(void *, const SegaModHost *)) {
  State &g = state();
  g = State{};
  g.bind = binding;
  g.phase_entry = phase_entry;
}

inline std::uint64_t fnv1a64(const std::uint8_t *data, std::size_t n) {
  std::uint64_t h = 14695981039346656037ULL;
  for (std::size_t i = 0; i < n; ++i) { h ^= data[i]; h *= 1099511628211ULL; }
  return h;
}

inline RenderView render_view() {
  State &g = state();
  RenderView v;
  if (g.bind.script_view != nullptr && g.bind.script_view(v)) return v;
  v.ops = &g.visible.overlay;
  v.layers = &g.visible.layers;
  v.scene = &g.visible.scene;
  v.sprites = &g.visible.sprites;
  v.set = g.have_visible_set ? g.visible_set.get() : nullptr;
  v.fallback_x = g.visible.fallback_x;
  v.fallback_y = g.visible.fallback_y;
  v.declined = g.visible.declined;
  v.decline_reason = g.visible.decline_reason;
  return v;
}

// ---- SEG-138-T011: the typed ABI 2 render API (SegaGenesisRenderApi). The rules are luau_api.cpp's (shared with the Luau bindings); a refusal is a fault of the callback with the scheduler's stable cause. ----
inline bool in_render() { return state().bind.in_render != nullptr && state().bind.in_render(); }
inline void fault(const char *cause) { if (state().bind.fault != nullptr) state().bind.fault(cause); }
inline bool granted(unsigned capability) { return state().bind.granted != nullptr && state().bind.granted(capability); }
inline int refused_phase() { fault("phase"); return SEGA_MOD_E_PHASE; }
// The render table is published for overlay.rgba OR scenery.words (a scenery-only provider needs scenery_window), so every overlay/HUD output call checks its own grant: a scenery-only provider cannot draw a HUD through
// the shared table. Returns 0 when the call may proceed, else the status (phase is checked first, as everywhere).
inline int overlay_gate() {
  if (!in_render()) return refused_phase();
  if (!granted(SEGA_MOD_CAP_OVERLAY_RGBA)) { fault("capability"); return SEGA_MOD_E_CAPABILITY; }
  return SEGA_MOD_OK;
}
inline int answer(const luau::OverlayCall &r) {
  if (r.status == luau::OverlayCall::Status::ok) return SEGA_MOD_OK;
  const bool budget = r.status == luau::OverlayCall::Status::budget;
  fault(budget ? "budget" : "range");
  return budget ? SEGA_MOD_E_BUDGET : SEGA_MOD_E_RANGE;
}
inline luau::OverlayLayerDecl layer_decl(std::uint32_t index, std::uint32_t anchor, std::uint32_t reference, std::int32_t dx, std::int32_t dy, std::uint32_t w, std::uint32_t h, std::uint32_t z) {
  luau::OverlayLayerDecl d;
  d.index = static_cast<int>(index > 1000U ? 1000U : index);
  d.anchor = static_cast<int>(anchor > 1000U ? 1000U : anchor);
  d.reference = static_cast<int>(reference > 1000U ? 1000U : reference);
  d.dx = dx;
  d.dy = dy;
  d.w = static_cast<int>(w > 100000U ? 100000U : w);
  d.h = static_cast<int>(h > 100000U ? 100000U : h);
  d.z = static_cast<int>(z > 1000U ? 1000U : z);
  return d;
}
inline int api_overlay_layer(std::uint32_t index, std::uint32_t anchor, std::uint32_t reference, std::int32_t dx, std::int32_t dy, std::uint32_t w, std::uint32_t h, std::uint32_t z) {
  if (const int gate = overlay_gate(); gate != SEGA_MOD_OK) return gate;
  return answer(luau::overlay_declare_layer(state().staged, layer_decl(index, anchor, reference, dx, dy, w, h, z)));
}
inline int api_overlay_target(std::uint32_t index) { const int gate = overlay_gate(); return gate != SEGA_MOD_OK ? gate : answer(luau::overlay_select_target(state().staged, state().target, index)); }
inline int api_overlay_rect(std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h, std::uint32_t rgba) {
  const int gate = overlay_gate();
  return gate != SEGA_MOD_OK ? gate : answer(luau::overlay_rect(state().staged, state().target, x, y, w, h, rgba));
}
inline int api_overlay_text(std::int32_t x, std::int32_t y, const char *ascii, std::uint32_t len, std::uint32_t rgba) {
  if (const int gate = overlay_gate(); gate != SEGA_MOD_OK) return gate;
  if (ascii == nullptr && len != 0U) { fault("range"); return SEGA_MOD_E_RANGE; }
  return answer(luau::overlay_text(state().staged, state().target, x, y, std::string_view(ascii != nullptr ? ascii : "", len), rgba));
}
// SEG-152-T005 (ADR 0320 decision 6): the bounded RGBA bitmap calls: validation, clamping, budgets and notes are luau_api.cpp's (one implementation for the staged output the one compositor consumes).
inline int api_overlay_bitmap(std::int32_t x, std::int32_t y, std::uint32_t w, std::uint32_t h, const std::uint8_t *rgba, std::uint32_t stride_bytes) {
  const int gate = overlay_gate();
  return gate != SEGA_MOD_OK ? gate : answer(luau::overlay_bitmap(state().staged, state().target, x, y, w, h, rgba, stride_bytes));
}
inline int api_overlay_layer_bitmap(std::uint32_t index, std::uint32_t anchor, std::uint32_t reference, std::int32_t dx, std::int32_t dy, std::uint32_t w, std::uint32_t h, std::uint32_t z) {
  if (const int gate = overlay_gate(); gate != SEGA_MOD_OK) return gate;
  return answer(luau::overlay_declare_bitmap_layer(state().staged, layer_decl(index, anchor, reference, dx, dy, w, h, z)));
}
inline int api_overlay_layer_clip(std::uint32_t index, std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h) {
  const int gate = overlay_gate();
  return gate != SEGA_MOD_OK ? gate : answer(luau::overlay_layer_clip(state().staged, index, x, y, w, h));
}
inline int api_overlay_fallback(std::uint32_t x, std::uint32_t y) { const int gate = overlay_gate(); return gate != SEGA_MOD_OK ? gate : answer(luau::overlay_fallback(state().staged, x, y)); }
// SEG-152-T006 (ADR 0320 decision 7): a refusal is not a fault. The provider-selectable reasons are the ABI 1 provider-owned vocabulary; STALE_STATE and FAULT are host-originated (a provider must not impersonate them).
inline int api_decline(std::uint32_t components, std::uint32_t reason) {
  if (!in_render()) return refused_phase();
  const std::uint32_t known = SEGA_GEN_COMPONENT_HUD | SEGA_GEN_COMPONENT_SCENERY | SEGA_GEN_COMPONENT_SPRITES;
  const bool selectable = reason == SEGA_GEN_REASON_UNSUPPORTED_SCENE || reason == SEGA_GEN_REASON_BAD_STATE || reason == SEGA_GEN_REASON_BAD_SCROLL || reason == SEGA_GEN_REASON_MISMATCH;
  if (components == 0U || (components & ~known) != 0U || !selectable) { fault("range"); return SEGA_MOD_E_RANGE; }
  State &g = state();
  if (g.staged.declined == 0U) g.staged.decline_reason = reason;   // the first reason wins; the components accumulate
  g.staged.declined |= components;
  return SEGA_MOD_OK;
}
inline int api_scene(const char *id, std::uint32_t len) {
  if (!in_render()) return refused_phase();
  if (id == nullptr) { fault("range"); return SEGA_MOD_E_RANGE; }
  return answer(luau::overlay_scene(state().staged, std::string_view(id, len)));
}
inline int api_virtual_sprites(const GenesisVirtualSpriteSet *set) {
  if (const int gate = overlay_gate(); gate != SEGA_MOD_OK) return gate;   // documented as needing overlay.rgba
  State &g = state();
  if (set == nullptr || g.have_staged_set) { fault("range"); return SEGA_MOD_E_RANGE; }   // one set per callback, and a set is required
  if (!g.staged_set) g.staged_set = std::make_unique<GenesisVirtualSpriteSet>();
  std::memcpy(g.staged_set.get(), set, sizeof *set);
  g.have_staged_set = true;
  return SEGA_MOD_OK;
}
inline int api_scenery_window(std::uint32_t plane, std::int32_t cell_x0, std::int32_t cell_y0, std::uint32_t cols, std::uint32_t rows, const std::uint16_t *words) {
  if (!in_render()) return refused_phase();
  if (!granted(SEGA_MOD_CAP_SCENERY_WORDS)) { fault("capability"); return SEGA_MOD_E_CAPABILITY; }
  State &g = state();
  if (!scenery::submission_in_range(plane, cell_x0, cell_y0, cols, rows, words, plane < 2U && g.staged_scenery[plane][0].present && g.staged_scenery[plane][1].present)) {
    fault("range");   // at most two windows per plane per callback, inside the declared bounds
    return SEGA_MOD_E_RANGE;
  }
  SceneryWindow &w = g.staged_scenery[plane][g.staged_scenery[plane][0].present ? 1U : 0U];   // the first free slot of the plane; a third window was refused above (range fault)
  w.present = true;
  w.x0 = cell_x0;
  w.y0 = cell_y0;
  w.cols = cols;
  w.rows = rows;
  w.words.assign(words, words + static_cast<std::size_t>(cols) * rows);
  return SEGA_MOD_OK;
}
// SEG-152-T007: marks screen rows of one plane as answered by the VDP's own plane as a provider word (ABI 1 own_plane). Needs `scenery.words`, like scenery_window; validated before anything is staged.
inline int api_scenery_generic_rows(std::uint32_t plane, const std::uint8_t *mask, std::uint32_t rows, std::uint32_t mask_bytes) {
  if (!in_render()) return refused_phase();
  if (!granted(SEGA_MOD_CAP_SCENERY_WORDS)) { fault("capability"); return SEGA_MOD_E_CAPABILITY; }
  State &g = state();
  if (!scenery::mask_in_range(plane, mask, rows, mask_bytes) || g.staged_row_mask_submitted[plane]) {
    fault("range");
    return SEGA_MOD_E_RANGE;
  }
  scenery::mask_store(g.staged_row_mask[plane], mask, mask_bytes);
  g.staged_row_mask_submitted[plane] = true;
  return SEGA_MOD_OK;
}
// SEG-148-T019 (ABI minor 7, ADR 0362): marks screen rows of one plane whose answers are approximate. Same mask contract as scenery_generic_rows; it changes only the credit (scenery_word), never what is shown.
inline int api_scenery_approximate(std::uint32_t plane, const std::uint8_t *mask, std::uint32_t rows, std::uint32_t mask_bytes) {
  if (!in_render()) return refused_phase();
  if (!granted(SEGA_MOD_CAP_SCENERY_WORDS)) { fault("capability"); return SEGA_MOD_E_CAPABILITY; }
  State &g = state();
  if (!scenery::mask_in_range(plane, mask, rows, mask_bytes) || g.staged_approximate_submitted[plane]) {
    fault("range");
    return SEGA_MOD_E_RANGE;
  }
  scenery::mask_store(g.staged_approximate[plane], mask, mask_bytes);
  g.staged_approximate_submitted[plane] = true;
  return SEGA_MOD_OK;
}
// SEG-152-T017 (ABI minor 3): per-row world-origin delta in whole plane cells (see mod_scenery_window.hpp). Needs `scenery.words`; validated before anything is staged; one submission per plane per callback.
inline int api_scenery_row_origin(std::uint32_t plane, const std::int16_t *delta_cells, std::uint32_t rows, std::uint32_t bytes) {
  if (!in_render()) return refused_phase();
  if (!granted(SEGA_MOD_CAP_SCENERY_WORDS)) { fault("capability"); return SEGA_MOD_E_CAPABILITY; }
  State &g = state();
  if (!scenery::origin_in_range(plane, delta_cells, rows, bytes) || g.staged_row_origin_submitted[plane]) {
    fault("range");
    return SEGA_MOD_E_RANGE;
  }
  scenery::origin_store(g.staged_row_origin[plane], delta_cells, rows);
  g.staged_row_origin_submitted[plane] = true;
  return SEGA_MOD_OK;
}
// ADR 0315: the per-side margin of the host's most recently PUBLISHED extension result, read from the target's own publication (never cached): zero for Original, 4:3, a failed production or before the first one,
// because the producer publishes a result (status NONE / UNAVAILABLE, side 0) for every frame, including the ones that return before prepare().
inline std::uint32_t current_margin() {
  const GenesisFrameExtension *ext = state().bind.target != nullptr ? state().bind.target() : nullptr;
  if (ext == nullptr) return 0U;
  const GenesisExtensionResult &r = ext->result;
  return ext->extension_shown != 0U && (r.status == GENESIS_EXT_AVAILABLE || r.status == GENESIS_EXT_PARTIAL) ? r.side : 0U;
}
inline int api_view_margin(std::uint32_t *margin_px) {
  if (!in_render()) return refused_phase();
  if (margin_px == nullptr) { fault("range"); return SEGA_MOD_E_RANGE; }
  *margin_px = state().exact_running ? state().exact_side : current_margin();   // inside an exact-frame callback the margin is the one of the frame being produced
  return SEGA_MOD_OK;
}
inline int api_view_left(std::uint32_t left_px, std::uint32_t margin_px) {
  if (!in_render()) return refused_phase();
  if (left_px > 2U * 672U || margin_px > 672U) { fault("range"); return SEGA_MOD_E_RANGE; }   // 672 = SV_EXT_MAX_SIDE; whether it fits the planned total is the host's validation at production
  state().staged_left_px = static_cast<std::int64_t>(left_px);
  state().staged_left_margin = margin_px;   // the margin the provider computed for, not the one the host happens to show at the call
  return SEGA_MOD_OK;
}
// SEG-148-T015 (ABI minor 7, ADR 0358): the HUD and/or virtual sprites of this callback were laid out for its declared view (placement and/or scenery); see prepare() for the withdrawal.
inline int api_view_bound(std::uint32_t components) {
  if (!in_render()) return refused_phase();
  const std::uint32_t known = SEGA_GEN_COMPONENT_HUD | SEGA_GEN_COMPONENT_SPRITES;
  if (components == 0U || (components & ~known) != 0U) { fault("range"); return SEGA_MOD_E_RANGE; }
  state().staged_bound |= components;
  return SEGA_MOD_OK;
}

// SEG-148-T015 (ABI minor 7, ADR 0360): names sprite-table entries of the presented frame that are not drawn in the presented picture. Output only, like the HUD it belongs to: needs overlay.rgba.
inline int api_suppress_sprites(const std::uint8_t *entries, std::uint32_t count) {
  if (const int gate = overlay_gate(); gate != SEGA_MOD_OK) return gate;
  bool valid = entries != nullptr && count >= 1U && count <= GENESIS_SPRITE_SUPPRESS_ENTRIES;
  for (std::uint32_t i = 0; valid && i < count; ++i) valid = entries[i] < GENESIS_SPRITE_SUPPRESS_ENTRIES;
  if (!valid) { fault("range"); return SEGA_MOD_E_RANGE; }
  for (std::uint32_t i = 0; i < count; ++i) state().staged_suppress[entries[i] >> 3U] |= static_cast<std::uint8_t>(1U << (entries[i] & 7U));
  return SEGA_MOD_OK;
}

// SEG-153-T094 (ABI minor 7, ADR 0380): the vertical scroll of column groups beside the picture. Needs `scenery.words`; one submission per plane per callback.
inline int api_scenery_column_scroll(std::uint32_t plane, std::int32_t first, const std::int16_t *vscroll, std::uint32_t count) {
  if (!in_render()) return refused_phase();
  if (!granted(SEGA_MOD_CAP_SCENERY_WORDS)) { fault("capability"); return SEGA_MOD_E_CAPABILITY; }
  State &g = state();
  if (plane > 1U || vscroll == nullptr || count == 0U || count > SEGA_GEN_COLUMN_SCROLL_COUNT || first < SEGA_GEN_COLUMN_SCROLL_FIRST ||
      first - SEGA_GEN_COLUMN_SCROLL_FIRST > static_cast<std::int32_t>(SEGA_GEN_COLUMN_SCROLL_COUNT - count) || g.staged_columns_submitted[plane]) {
    fault("range");
    return SEGA_MOD_E_RANGE;
  }
  for (std::uint32_t i = 0; i < count; ++i) {
    const auto at = static_cast<std::size_t>(first - SEGA_GEN_COLUMN_SCROLL_FIRST) + i;
    g.staged_columns.have[plane][at] = 1U;
    g.staged_columns.value[plane][at] = vscroll[i];
  }
  g.staged_columns_submitted[plane] = true;
  return SEGA_MOD_OK;
}
static_assert(SEGA_GEN_COLUMN_SCROLL_FIRST == GENESIS_VDP_COLUMN_FIRST && SEGA_GEN_COLUMN_SCROLL_COUNT == GENESIS_VDP_COLUMN_COUNT, "the SDK's column range is the renderer's");

// SEG-152-T004 (ADR 0320 decision 5): the typed helper table re-exports the host's existing functions; there is no second VDP interpretation here.
inline const SegaGenesisVdpHelpers *vdp_helpers() {
  static const SegaGenesisVdpHelpers table = [] {
    const GenesisCompatHost *h = genesis_native_compat_host();
    SegaGenesisVdpHelpers t{};
    t.size = sizeof t;
    t.read_hscroll = h->read_hscroll;
    t.read_vscroll = h->read_vscroll;
    t.vscroll_is_per_column = h->vscroll_is_per_column;
    t.cram_rgb = h->cram_rgb;
    return t;
  }();
  return &table;
}
static_assert(SEGA_GEN_COMPONENT_HUD == GENESIS_COMPAT_HUD && SEGA_GEN_COMPONENT_SCENERY == GENESIS_COMPAT_SCENERY && SEGA_GEN_COMPONENT_SPRITES == GENESIS_COMPAT_SPRITES &&
              SEGA_GEN_REASON_UNSUPPORTED_SCENE == GENESIS_COMPAT_UNSUPPORTED_SCENE && SEGA_GEN_REASON_BAD_STATE == GENESIS_COMPAT_BAD_STATE && SEGA_GEN_REASON_BAD_SCROLL == GENESIS_COMPAT_BAD_SCROLL &&
              SEGA_GEN_REASON_MISMATCH == GENESIS_COMPAT_MISMATCH, "the ABI 2 component and reason values are the ABI 1 ones");
static_assert(sizeof(SegaGenesisFrameLine) == sizeof(GenesisCompatLine) && offsetof(SegaGenesisFrameLine, cram) == offsetof(GenesisCompatLine, cram) && offsetof(SegaGenesisFrameLine, vsram) == offsetof(GenesisCompatLine, vsram),
              "the ABI 2 frame line has the layout of the ABI 1 compat line");

inline const SegaGenesisRenderApi *render_api() {
  static const SegaGenesisRenderApi table = {sizeof(SegaGenesisRenderApi), api_overlay_layer, api_overlay_target, api_overlay_rect, api_overlay_text, api_scene, api_virtual_sprites, api_scenery_window, api_view_margin, api_view_left,
                                             {nullptr, nullptr, nullptr, nullptr}, api_overlay_bitmap, api_overlay_layer_bitmap, api_overlay_layer_clip, api_overlay_fallback, api_decline, api_scenery_generic_rows, api_scenery_row_origin,
                                             api_view_bound, api_suppress_sprites, api_scenery_approximate, api_scenery_column_scroll};
  return &table;
}

// The provider's `phase` entry, wrapped: a render callback starts from an empty staging area, and what it staged becomes visible only if the callback finished without a fault (a faulted callback leaves nothing).
inline void wrapped_phase(void *provider_state, const SegaModHost *host) {
  State &g = state();
  const bool render = host->phase == SEGA_MOD_PHASE_RENDER;
  if (render) {
    g.staged = luau::Output{}; g.target = 0; g.visible = luau::Output{}; g.have_staged_set = false; g.have_visible_set = false;
    for (auto &plane_windows : g.staged_scenery) for (SceneryWindow &w : plane_windows) w = SceneryWindow{};
    for (auto &plane_windows : g.visible_scenery) for (SceneryWindow &w : plane_windows) w = SceneryWindow{};   // nothing of an earlier frame survives the start of a render callback
    for (unsigned plane = 0; plane < 2U; ++plane) { g.staged_row_mask[plane] = scenery::RowMask{}; g.visible_row_mask[plane] = scenery::RowMask{}; g.staged_row_origin[plane] = scenery::RowOrigin{}; g.visible_row_origin[plane] = scenery::RowOrigin{}; g.staged_row_origin_submitted[plane] = false; g.staged_row_mask_submitted[plane] = false; }
    for (unsigned plane = 0; plane < 2U; ++plane) { g.staged_approximate[plane] = scenery::RowMask{}; g.visible_approximate[plane] = scenery::RowMask{}; g.staged_approximate_submitted[plane] = false; }
    g.staged_left_px = g.visible_left_px = -1;
    g.staged_bound = g.visible_bound = 0U;
    std::memset(g.staged_suppress, 0, sizeof g.staged_suppress);
    std::memset(g.visible_suppress, 0, sizeof g.visible_suppress);
    g.staged_columns = g.visible_columns = GenesisVdpColumnScroll{};
    g.staged_columns_submitted[0] = g.staged_columns_submitted[1] = false;
  }
  g.phase_entry(provider_state, host);
  if (render && g.bind.callback_ok()) {
    g.visible = std::move(g.staged);
    if (g.have_staged_set) {
      std::swap(g.visible_set, g.staged_set); g.have_visible_set = true;
      g.visible_set_frame = host->frame;
      const std::uint8_t *copy = g.bind.render_copy();
      g.visible_set_digest_valid = copy != nullptr;
      g.visible_set_digest = copy != nullptr ? fnv1a64(copy, kWorkRamBytes) : 0U;
    }
    for (unsigned plane = 0; plane < 2U; ++plane) for (unsigned k = 0; k < 2U; ++k) std::swap(g.visible_scenery[plane][k], g.staged_scenery[plane][k]);
    for (unsigned plane = 0; plane < 2U; ++plane) { std::swap(g.visible_row_mask[plane], g.staged_row_mask[plane]); std::swap(g.visible_row_origin[plane], g.staged_row_origin[plane]); std::swap(g.visible_approximate[plane], g.staged_approximate[plane]); }
    g.visible_scenery_frame = host->frame;
    g.visible_left_px = g.staged_left_px;
    g.visible_left_margin = g.staged_left_margin;
    g.visible_bound = g.staged_bound;
    std::memcpy(g.visible_suppress, g.staged_suppress, sizeof g.visible_suppress);
    g.visible_columns = g.staged_columns;
  }
  if (render) {
    g.staged_left_px = -1;
    g.staged_bound = 0U;
    std::memset(g.staged_suppress, 0, sizeof g.staged_suppress);
    g.staged = luau::Output{}; g.have_staged_set = false;
    for (auto &plane_windows : g.staged_scenery) for (SceneryWindow &w : plane_windows) w = SceneryWindow{};
    for (unsigned plane = 0; plane < 2U; ++plane) { g.staged_row_mask[plane] = scenery::RowMask{}; g.staged_row_mask_submitted[plane] = false; g.staged_row_origin[plane] = scenery::RowOrigin{}; g.staged_row_origin_submitted[plane] = false; }
    for (unsigned plane = 0; plane < 2U; ++plane) { g.staged_approximate[plane] = scenery::RowMask{}; g.staged_approximate_submitted[plane] = false; }
  }
}

// ---- SEG-138-T010: the compatibility table that presents the mod's render output (the producer calls prepare, then scenery_word per off-picture cell, then hud). ----
inline void prepare(void *, const GenesisCompatFrame *frame, GenesisCompatDecision *out) {
  State &g = state();
  Presented &p = g.p;
  out->accepted = 0;
  out->reason = GENESIS_COMPAT_OK;
  p.have = false;
  p.have_sprites = false;
  p.have_set = false;
  p.scenery = false;
  p.left_ok = false;
  p.bound = 0U;
  p.scenery_failed = false;
  g.exact_served = false;
  if ((frame->requested & (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY)) == 0) return;
  if (g.bind.usable == nullptr || !g.bind.usable()) {   // a faulted mod presents nothing; the guest and the picture go on
    out->reason = GENESIS_COMPAT_FAULT;
    return;
  }
  unsigned accepted = 0;
  // ADR 0320 (SEG-152-T003): an exact-frame provider (it required frame.vdp) has its `render` callback run HERE, once per produced frame, with an immutable copy of this frame's data. What it stages is consumed by this very
  // call: there is no epoch to bind, so nothing of another frame can be served. An ordinary provider is untouched (its callback ran earlier; the epoch rules below apply).
  const bool exact = g.bind.exact != nullptr && g.bind.exact();
  std::uint32_t eff_side = frame->side;
  if (exact) {
    const GenesisFrameExtension *ext = g.bind.target != nullptr ? g.bind.target() : nullptr;
    eff_side = ext == nullptr || ext->extension_shown != 0U ? frame->side : 0U;   // Original and exact 4:3 show no extension: the view reports side 0 (ADR 0315)
    ExactFrame ef;
    ef.work_ram = frame->work_ram;
    ef.vram = frame->vram;
    ef.lines = reinterpret_cast<const SegaGenesisFrameLine *>(frame->lines);
    ef.line_count = frame->line_count;
    ef.width = frame->width; ef.height = frame->height; ef.side = eff_side; ef.requested = frame->requested;
    g.exact_side = eff_side;
    g.exact_running = true;
    const int ran = g.bind.present(ef);
    g.exact_running = false;
    if (!ran) {
      if (!g.bind.usable()) out->reason = GENESIS_COMPAT_FAULT;   // a genuine callback fault: nothing staged is served
      return;
    }
    g.exact_served = true;
  }
  // SEG-140-T011: a window belongs to exactly one produced frame: the one the ordinary render callback describes (Binding::epoch_current), or the frame an exact-frame callback ran for. A window committed for any other
  // frame (a rewind, a load, a skipped callback), or none, is never served.
  const bool current = g.exact_served || (!exact && g.bind.epoch_current(g.visible_scenery_frame));
  if (current && (g.staged_columns_submitted[0] || g.staged_columns_submitted[1])) genesis_vdp_column_scroll_set(&g.visible_columns);   // ADR 0380: the same epoch as the windows
  // ADR 0315: framing is a render-API feature of its own, independent of scenery: a provider with generic scenery can request a placement without claiming authored scenery. It is served only for the frame it was
  // declared for (the same epoch), only when it was computed for the margin this frame is produced with, and only inside the planned total; anything else is the centred layout.
  const bool declared = current && g.visible_left_px >= 0;
  p.left_ok = declared && eff_side > 0U && g.visible_left_margin == eff_side && g.visible_left_px <= 2 * static_cast<std::int64_t>(eff_side);
  if ((frame->requested & GENESIS_COMPAT_SCENERY) != 0U) {
    p.scenery = current && (g.visible_scenery[0][0].present || g.visible_scenery[1][0].present || g.visible_row_mask[0].any || g.visible_row_mask[1].any);   // ADR 0314: a frame is served when at least one plane has a window (an empty plane is a window of blank cells); a plane without one is left to the generic extension
    if (p.scenery) accepted |= GENESIS_COMPAT_SCENERY;
    // The windows of a callback that declared a placement were built for THAT view: when the placement is not valid for this frame's geometry they are not served either (they would answer the wrong
    // cells), so the scenery falls back to the generic extension. The HUD and sprite contributions are independent of the view and stay accepted. A provider that declared no placement is untouched.
    if (declared && !p.left_ok && p.scenery) { p.scenery = false; accepted &= ~static_cast<unsigned>(GENESIS_COMPAT_SCENERY); }
  }
  const RenderView view_now = render_view();
  std::uint32_t declined = view_now.declined;
  if (!current) declined = 0U;   // a refusal belongs to the frame of the callback that made it: the same epoch guard as the windows and the placement (a skipped callback, restore, rewind or any discontinuity drops it)
  // SEG-152-T006: components the provider refused for this frame (never a fault): their output is discarded, the generic path serves them
  if ((declined & GENESIS_COMPAT_SCENERY) != 0U) { p.scenery = false; accepted &= ~static_cast<unsigned>(GENESIS_COMPAT_SCENERY); }
  // SEG-148-T015 (view_bound, ADR 0358): components the callback bound to its declared view go with that view. The view is withdrawn for this frame when the callback is not the frame's own, when its
  // placement is not served (another margin, out of range, Original, a wholly declined frame), or when it submitted scenery (windows or generic rows) that is not served. A failed cell during production
  // withdraws it too (hud(), which the producer calls after every scenery_word). Unbound components are untouched.
  const bool had_scenery = g.visible_scenery[0][0].present || g.visible_scenery[1][0].present || g.visible_row_mask[0].any || g.visible_row_mask[1].any;
  const bool view_withdrawn = !current || (g.visible_left_px >= 0 && (!p.left_ok || declined == (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_SPRITES))) || (had_scenery && !p.scenery);
  const std::uint32_t withdrawn = view_withdrawn ? g.visible_bound : 0U;   // only the native route can bind (a script route never calls api_view_bound: visible_bound stays 0)
  p.bound = view_withdrawn ? 0U : g.visible_bound;                         // still bound to a view that is served so far: withdrawn by hud() if a scenery cell fails during production
  p.scenery_failed = false;
  if ((frame->requested & GENESIS_COMPAT_HUD) != 0U) {
    const RenderView &view = view_now;
    static const std::vector<luau::OverlayOp> no_ops;
    const bool hud_declined = ((declined | withdrawn) & GENESIS_COMPAT_HUD) != 0U;   // a declined HUD presents no overlay or layer; the virtual sprites are the SPRITES component's and are declined separately
    const std::vector<luau::OverlayOp> &ops = hud_declined ? no_ops : *view.ops;
    p.have_sprites = view.sprites->total > 0 && ((declined | withdrawn) & GENESIS_COMPAT_SPRITES) == 0U;
    if (p.have_sprites) p.sprites = *view.sprites;
    p.set = view.set;
    p.have_set = view.set != nullptr && view.set->count > 0 && ((declined | withdrawn) & GENESIS_COMPAT_SPRITES) == 0U;
    if (p.have_set && frame->work_ram != nullptr) {   // W04 gap B (a provider without frame.work_ram has no snapshot: the compositor then rejects game art as UNVERIFIED_STATE, as before): a set naming the game's own art must belong to THIS frame's epoch; otherwise the whole set is dropped (a stale submission, a restore, a rewind or a skipped callback never draws game art)
      bool verified = false;
      for (std::uint32_t i = 0; i < view.set->count && i < GENESIS_VSPRITE_MAX; ++i) verified = verified || view.set->sprites[i].provenance == GENESIS_VSPRITE_GAME_STATE_VERIFIED;
      const bool epoch = g.exact_served ? g.visible_set_digest_valid && fnv1a64(frame->work_ram, kWorkRamBytes) == g.visible_set_digest   // exact frame: the copy the callback ran against is this frame's own
                                        : g.bind.epoch_current(g.visible_set_frame) && g.visible_set_digest_valid && fnv1a64(frame->work_ram, kWorkRamBytes) == g.visible_set_digest;
      if (verified && !epoch) p.have_set = false;
    }
    if (!ops.empty() || p.have_sprites || p.have_set) {
      p.image = luau::rasterize_overlay(ops);
      p.fixed = false;
      for (const luau::OverlayOp &op : ops) p.fixed = p.fixed || op.layer == 0;
      p.layers.clear();
      if (!hud_declined) for (const luau::OverlayLayerDecl &d : *view.layers) p.layers.emplace_back(d, luau::rasterize_layer(d, ops));
      p.fallback_x = view.fallback_x;
      p.fallback_y = view.fallback_y;
      p.have = true;
      accepted |= GENESIS_COMPAT_HUD;
      // SEG-148-T015: the suppression belongs to the HUD that replaces the sprites, to exactly the frame of its callback (entry numbers mean nothing for another frame), and to all of that callback's
      // drawn output: a declined or withdrawn HUD, or virtual sprites that are not served, leave the game's own sprites in the picture.
      const bool sprites_withheld = (view.sprites->total > 0 && !p.have_sprites) || (view.set != nullptr && view.set->count > 0 && !p.have_set);
      if (current) {
        genesis_vdp_sprite_suppress_set(g.visible_suppress);
        if (hud_declined || sprites_withheld) genesis_vdp_sprite_suppress_void();
      }
    }
  }
  out->accepted = accepted;
  if (accepted == 0U && declined != 0U) out->reason = static_cast<std::uint8_t>(view_now.decline_reason);   // SEG-152-T006: the provider's diagnostic, reported exactly as an ABI 1 decline (a host reason is never provider-selectable)
  if (declined == (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_SPRITES)) p.left_ok = false;   // a wholly declined frame is generic: no placement either
  if (p.left_ok) { out->left_px = static_cast<std::int32_t>(g.visible_left_px); out->has_left_px = 1U; }   // with the verdict OK even when no component is accepted (ADR 0315)
  if (accepted == 0U) return;
  const std::string &scene = *view_now.scene;
  if (!scene.empty() && scene.size() <= GENESIS_COMPAT_SCENE_MAX) std::memcpy(out->scene, scene.c_str(), scene.size() + 1U);
}
// SEG-140-T011: answers only from the committed window of the frame `prepare` accepted; a cell outside it is a failed answer (the host then withdraws the frame's authored-scenery claim), never a guess.
inline int scenery_word(void *, unsigned plane, unsigned row, int x, int hscroll, int vscroll, uint16_t *word) {
  State &g = state();
  if (!g.p.scenery || plane > 1U || word == nullptr) return 0;
  const int answer = scenery::answer(g.visible_row_mask[plane], g.visible_scenery[plane], static_cast<int>(row), x, hscroll, vscroll, word, GENESIS_COMPAT_WORD_VDP_START, GENESIS_COMPAT_WORD_GENERIC, &g.visible_row_origin[plane]);
  if (answer == 0) g.p.scenery_failed = true;   // SEG-148-T015: an unanswered cell withdraws the frame's authored scenery claim, and with it the components bound to the view (hud())
  // SEG-148-T019: an answered cell (a window word or the VDP's own word) of a row marked approximate is flagged for the producer; a generic or unanswered cell is what it was
  if ((answer == 1 || answer == GENESIS_COMPAT_WORD_VDP_START) && scenery::row_generic(g.visible_approximate[plane], row)) return answer | GENESIS_COMPAT_WORD_APPROXIMATE;
  return answer;   // SEG-152-T017: the per-row origin delta; SEG-152-T007: a marked screen row is the VDP's own word as a provider word (honoured only on this adapter's trusted attach); ADR 0314: a plane without a window is left to the generic extension
}
inline int hud(void *, GenesisCompatOverlay *out) {
  Presented &p = state().p;
  const std::uint32_t withdrawn = p.scenery_failed ? p.bound : 0U;   // SEG-148-T015 (view_bound): the scenery the view was built for failed during production
  const int hud_drawn = (withdrawn & GENESIS_COMPAT_HUD) == 0U ? luau::pack_hud(p.have, p.fixed, p.image, p.layers, out, p.fallback_x, p.fallback_y) : 0;
  if (withdrawn != 0U || (out->layer_rgba != nullptr ? out->layer_count != p.layers.size() : !p.layers.empty())) genesis_vdp_sprite_suppress_void();   // SEG-148-T015: part of the replacement is not delivered
  if ((withdrawn & GENESIS_COMPAT_SPRITES) != 0U) return hud_drawn != 0 ? 1 : 0;
  bool sprites = p.have_sprites && luau::pack_sprites(p.sprites, out->vsprites);
  if (p.have_set && out->vsprites != nullptr) {   // the native route's set is already the shared transport: copied as submitted
    std::memcpy(out->vsprites, p.set, sizeof *out->vsprites);
    sprites = true;
  }
  return hud_drawn != 0 || sprites ? 1 : 0;
}
inline const GenesisNativeCompat *compat_table() {
  static const GenesisNativeCompat table = {GENESIS_NATIVE_COMPAT_ABI, "scheduled-mod-host", 1, GENESIS_COMPAT_HUD | GENESIS_COMPAT_SPRITES | GENESIS_COMPAT_SCENERY, prepare, scenery_word, hud};
  return &table;
}

// The adapter-side GENESIS_CAP_* of a grant set (what the presentation target's compatibility attach takes): frame.work_ram, frame.vdp, scenery.words, overlay.rgba.
inline unsigned compat_caps(bool (*is_granted)(unsigned capability)) {
  return (is_granted(SEGA_MOD_CAP_FRAME_WORK_RAM) ? GENESIS_CAP_FRAME_WORK_RAM : 0U) | (is_granted(SEGA_MOD_CAP_FRAME_VDP) ? GENESIS_CAP_FRAME_VDP : 0U) |
         (is_granted(SEGA_MOD_CAP_SCENERY_WORDS) ? GENESIS_CAP_SCENERY_WORDS : 0U) | (is_granted(SEGA_MOD_CAP_OVERLAY_RGBA) ? GENESIS_CAP_OVERLAY_RGBA : 0U);
}

}  // namespace segarecomp::render_adapter

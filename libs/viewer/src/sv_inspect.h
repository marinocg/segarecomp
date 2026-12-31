/* ADR 0420: the inspector: the running game held still, advanced one picture at a time, with a magnifier that says what the console sent for a pixel, what the CRT television made of it and why. Part of sv_host.c, which
 * includes it once. Like the menu it runs while the adapter waits in sv_host_service, so holding the game changes nothing in it. */
#define INSPECT_CELLS_MIN 9
#define INSPECT_CELLS_MAX 41
#define INSPECT_PANES 3

static const SDL_Color inspect_text = {232, 240, 255, 255}, inspect_dim = {169, 183, 221, 255};

/* One line of keys, wrapped, along the bottom. Returns its height. */
static int draw_key_bar(SvHost *h, int out_w, int out_h, const char *text) {
  const int u = sv_host_ui_scale(out_w, out_h), lh = sv_ui_line_h(SV_FONT_BODY, u);
  int start[4], len[4], n, k, truncated = 0;
  n = sv_font_wrap(SV_FONT_BODY, text, u, out_w - 24 * u, 3, start, len, &truncated);
  sv_host_fill(h, 0, out_h - n * lh - 12 * u, out_w, n * lh + 12 * u, (SDL_Color){4, 8, 20, 170});
  for (k = 0; k < n; ++k) {
    char line[200];
    snprintf(line, sizeof line, "%.*s", len[k] < 190 ? len[k] : 190, text + start[k]);
    sv_ui_text(h, SV_FONT_BODY, u, (out_w - sv_ui_text_w(SV_FONT_BODY, u, line)) / 2, out_h - (n - k) * lh - 6 * u, inspect_text, line);
  }
  return n * lh + 12 * u;
}

/* The pixel of the shown picture under the mouse, from its upper left corner. 0 = the mouse is beside the picture. */
static int inspect_at(const SvHost *h, int *x, int *y) {
  const SvVideoSettings *v = &h->settings.video;
  const SDL_FRect *s = &h->inspect.shown;
  const SDL_Rect *d = &h->game_rect;
  float px, py;
  int left = 0;
  if (s->w < 1.0f || s->h < 1.0f || d->w < 1 || d->h < 1) return 0;
  px = (h->mouse_x + 0.5f - (float)d->x) / (float)d->w * 2.0f - 1.0f;
  py = (h->mouse_y + 0.5f - (float)d->y) / (float)d->h * 2.0f - 1.0f;
  left = h->tv_split && sv_host_tv_active(h) && px < 0.0f;   /* flat there */
  if (sv_host_tv_active(h) && v->tv_scaling) {
    if (!left && !h->tv_marks) {   /* as tube.frag does it */
      const float c = (float)v->tv_curvature / 100.0f, qx = px * (1.0f + c * 0.10f * py * py), qy = py * (1.0f + c * 0.14f * px * px);
      px = qx; py = qy;
    }
  } else if (!left && !h->tv_marks && !sv_crt_is_identity(v) && v->curvature > 0) {   /* the way back of sv_crt_warp */
    float nx = px, ny = py;
    int i;
    for (i = 0; i < 24; ++i) { float wx, wy; sv_crt_warp(nx, ny, v->curvature, &wx, &wy, NULL); nx += 0.7f * (px - wx); ny += 0.7f * (py - wy); }
    px = nx; py = ny;
  }
  if (!(px >= -1.0f && px < 1.0f && py >= -1.0f && py < 1.0f)) return 0;
  *x = SDL_clamp((int)((px * 0.5f + 0.5f) * s->w), 0, (int)s->w - 1);
  *y = SDL_clamp((int)((py * 0.5f + 0.5f) * s->h), 0, (int)s->h - 1);
  return 1;
}

/* One pixel of a texture, read back. */
static int inspect_read(SvHost *h, SDL_Texture *tex, int x, int y, Uint8 c[4]) {
  const SDL_FRect src = {(float)x, (float)y, 1.0f, 1.0f};
  SDL_Surface *got = NULL;
  int ok;
  if (h->inspect.probe == NULL) h->inspect.probe = SDL_CreateTexture(h->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, 1, 1);
  if (h->inspect.probe == NULL) return 0;
  SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
  SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
  if (SDL_SetRenderTarget(h->renderer, h->inspect.probe) && SDL_RenderTexture(h->renderer, tex, &src, NULL)) got = SDL_RenderReadPixels(h->renderer, NULL);
  SDL_SetRenderTarget(h->renderer, NULL);
  ok = got != NULL && SDL_ReadSurfacePixel(got, 0, 0, &c[0], &c[1], &c[2], &c[3]);
  SDL_DestroySurface(got);
  return ok;
}

/* What the inspector knows about a pixel of the shown picture. `tex` receives the pictures of the panes, `count` of them. */
static int inspect_look(SvHost *h, int x, int y, SvInspected *out, SDL_Texture *tex[INSPECT_PANES]) {
  const SDL_FRect *s = &h->inspect.shown;
  Uint8 c[4];
  memset(out, 0, sizeof *out);
  tex[0] = h->frame_tex;
  if (h->frame_tex == NULL || !inspect_read(h, h->frame_tex, (int)s->x + x, (int)s->y + y, c)) return 0;
  memcpy(out->raw, c, 3);
  out->x = (int)s->x + x - h->ext_side - h->ext_shift;
  out->y = (int)s->y + y;
  if (!sv_host_tv_active(h) || !tv_draw_signal(h->renderer, &h->tv, h->frame_tex, s, (int)s->w, (int)s->h, (int)s->w, 0, &h->settings.video, &h->inspect.look.tv) ||
      !tv_draw_patterns(h->renderer, &h->tv, h->frame_tex, s, (int)s->w, (int)s->h, 100, 1, &h->inspect.marks.tv)) return 1;
  tex[1] = h->inspect.look.tv.signal;
  tex[2] = h->inspect.marks.tv.patch;
  if (!inspect_read(h, tex[1], x, y, c)) return 1;
  memcpy(out->shown, c, 3);
  if (!inspect_read(h, tex[2], x, y, c)) return 1;
  out->what = 255 - c[3] <= SV_INSPECT_SMALL ? 255 - c[3] : 0;
  return INSPECT_PANES;
}

static void draw_inspector(SvHost *h, int out_w, int out_h) {
  static const char *const names[INSPECT_PANES] = {"Console", "Television", "Patterns"};
  static const char *const verdicts[] = {"No pattern: only softness applies", "Stripes or checkerboard: blends", "Dots at every fourth pixel or further: blend", "Gap in a pattern: blends with it", "Pattern too small to be sure: does not blend"};
  const int u = sv_host_ui_scale(out_w, out_h), lh = sv_ui_line_h(SV_FONT_BODY, u), pad = 8 * u;
  const int bar = draw_key_bar(h, out_w, out_h, sv_host_tv_active(h) ? "N: next picture   V: patterns   Wheel: magnifier   F9: look   Shift+F9: split view   F12: screenshot   F10 or Esc: play"
                                                                       : "N: next picture   Wheel: magnifier   F9: CRT Television   F12: screenshot   F10 or Esc: play");
  const SDL_FRect *s = &h->inspect.shown;
  SDL_Texture *tex[INSPECT_PANES] = {NULL, NULL, NULL};
  SvInspected p;
  char line[2][120];
  int x, y, k, panes, cols, rows, cell, w, hh, bx, by, x0, y0, tw;
  if (!inspect_at(h, &x, &y) || (panes = inspect_look(h, x, y, &p, tex)) == 0) { memset(&h->inspect.last, 0, sizeof h->inspect.last); return; }
  h->inspect.last = p;
  cols = SDL_min(h->inspect.cells, (int)s->w);
  rows = SDL_min(cols * 3 / 4 | 1, (int)s->h);
  cell = SDL_max(1, SDL_min((out_w - 2 * pad) / panes - pad, SDL_max(out_w / 5, 150 * u)) / cols);
  snprintf(line[0], sizeof line[0], "x %d  y %d   #%02X%02X%02X", p.x, p.y, p.raw[0], p.raw[1], p.raw[2]);
  line[1][0] = '\0';
  if (panes > 1) {
    const size_t n = strlen(line[0]);
    snprintf(line[0] + n, sizeof line[0] - n, " > #%02X%02X%02X", p.shown[0], p.shown[1], p.shown[2]);
    if (p.what > 0 && p.what < SV_INSPECT_SMALL && h->settings.video.tv_dots < 100) snprintf(line[1], sizeof line[1], "%s, at %d%%", verdicts[p.what], h->settings.video.tv_dots);
    else snprintf(line[1], sizeof line[1], "%s", verdicts[p.what]);
  }
  w = panes * (cols * cell + pad) + pad;
  for (k = 0; k < 2; ++k) { tw = sv_ui_text_w(SV_FONT_BODY, u, line[k]) + 2 * pad; if (tw > w) w = tw; }
  hh = rows * cell + (panes > 1 ? 3 : 2) * lh + 3 * pad;
  bx = (out_w - w) / 2;
  by = h->mouse_y > (float)out_h * 0.5f ? pad : out_h - bar - hh - pad;   /* never over the pixel in question */
  sv_ui_frame(h, bx, by, w, hh, u, (SDL_Color){5, 12, 30, 240}, (SDL_Color){35, 62, 120, 255}, (SDL_Color){77, 103, 167, 255}, 0);
  x0 = SDL_clamp(x - cols / 2, 0, (int)s->w - cols);
  y0 = SDL_clamp(y - rows / 2, 0, (int)s->h - rows);
  for (k = 0; k < panes; ++k) {
    const SDL_FRect d = {(float)(bx + pad + k * (cols * cell + pad)), (float)(by + pad + lh), (float)(cols * cell), (float)(rows * cell)};
    const SDL_FRect src = {(float)x0 + (k == 0 ? s->x : 0.0f), (float)y0 + (k == 0 ? s->y : 0.0f), (float)cols, (float)rows};
    SDL_FRect mark = {d.x + (float)((x - x0) * cell) - 1.0f, d.y + (float)((y - y0) * cell) - 1.0f, (float)cell + 2.0f, (float)cell + 2.0f};
    sv_ui_text(h, SV_FONT_BODY, u, (int)d.x, by + pad / 2, inspect_dim, names[k]);
    SDL_SetTextureScaleMode(tex[k], SDL_SCALEMODE_NEAREST);
    SDL_SetTextureBlendMode(tex[k], SDL_BLENDMODE_NONE);
    SDL_RenderTexture(h->renderer, tex[k], &src, &d);
    SDL_SetRenderDrawBlendMode(h->renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(h->renderer, 0, 0, 0, 255);
    SDL_RenderRect(h->renderer, &mark);
    mark.x -= 1.0f; mark.y -= 1.0f; mark.w += 2.0f; mark.h += 2.0f;
    SDL_SetRenderDrawColor(h->renderer, 255, 255, 255, 255);
    SDL_RenderRect(h->renderer, &mark);
  }
  for (k = 0; k < (panes > 1 ? 2 : 1); ++k) sv_ui_text(h, SV_FONT_BODY, u, bx + pad, by + hh - pad - ((panes > 1 ? 2 : 1) - k) * lh, k == 0 ? inspect_text : inspect_dim, line[k]);
}

static void inspect_marks(SvHost *h) {
  if (!sv_host_tv_active(h)) { sv_host_toast(h, "The pattern view needs CRT Television (F9)"); return; }
  h->tv_marks = !h->tv_marks;
  sv_host_toast(h, h->tv_marks ? "Green blends, blue dots blend, yellow gaps close, red stays" : "Pattern view off");
}
static void inspect_key_used(SvHost *h, int scancode) { h->key_held[scancode] = 0; h->key_latch[scancode] = 0; }   /* never reaches the game */

/* Holds the game until one more picture is wanted (stays open: the next service after that picture holds again) or the player goes on. What is held down stays held, so a step sees the player's buttons. */
static void inspect_run(SvHost *h) {
  SDL_Event e;
  int done = 0, step = 0, iteration = 0, i;
  if (!h->inspect.open) {
    h->inspect.open = 1;
    if (h->inspect.cells < INSPECT_CELLS_MIN) h->inspect.cells = 21;
    SDL_GetMouseState(&h->mouse_x, &h->mouse_y);
    SDL_RenderCoordinatesFromWindow(h->renderer, h->mouse_x, h->mouse_y, &h->mouse_x, &h->mouse_y);
  }
  h->hint_done = 1;
  h->menu_open = 1;
  if (h->audio != NULL) { SDL_PauseAudioStreamDevice(h->audio); SDL_ClearAudioStream(h->audio); }
  while (!done && !step && !h->quit) {
    bool got;
    draw_scene(h, 0);
    if (h->hook != NULL && h->hook(h->hook_ctx, h, iteration++) != 0) done = 1;
    SDL_RenderPresent(h->renderer);
    for (got = SDL_WaitEventTimeout(&e, 33); got; got = !done && !step && SDL_PollEvent(&e)) {   /* the events after the last one are the game's */
      common_event(h, &e);
      if (e.type == SDL_EVENT_KEY_DOWN) {
        const int sc = (int)e.key.scancode;
        if (sc == SDL_SCANCODE_N) { step = 1; inspect_key_used(h, sc); }   /* held down it runs slowly */
        else if (e.key.repeat) continue;
        else if (sc == SDL_SCANCODE_F10 || is_menu_key(h, sc)) { done = 1; inspect_key_used(h, sc); }
        else if (sc == SDL_SCANCODE_V) { inspect_marks(h); inspect_key_used(h, sc); }
        else if (sc == SDL_SCANCODE_F9 && (e.key.mod & SDL_KMOD_SHIFT) == 0) sv_host_tv_next(h);
        else if (sc == SDL_SCANCODE_F9 && sv_host_tv_active(h)) h->tv_split = !h->tv_split;
        else if (sc == SDL_SCANCODE_F11) sv_host_toggle_fullscreen(h);
        else if (sc == SDL_SCANCODE_F12) sv_host_take_screenshot(h);
      } else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        if (e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK || e.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE) done = 1;
      } else if (e.type == SDL_EVENT_MOUSE_MOTION) {
        SDL_ConvertEventToRenderCoordinates(h->renderer, &e);
        h->mouse_x = e.motion.x; h->mouse_y = e.motion.y;
      } else if (e.type == SDL_EVENT_MOUSE_WHEEL && e.wheel.y != 0.0f)
        h->inspect.cells = SDL_clamp(h->inspect.cells + (e.wheel.y > 0.0f ? -4 : 4), INSPECT_CELLS_MIN, INSPECT_CELLS_MAX);
    }
  }
  memset(h->key_latch, 0, sizeof h->key_latch);   /* what was tapped meanwhile was not for the game */
  for (i = 0; i < h->pad_count; ++i) h->pads[i].latched = 0;
  h->back_since = 0u;
  h->menu_open = 0;
  h->inspect.from = h->frames_presented;
  if (done || h->quit) h->inspect.open = 0;
  if (h->audio != NULL) { SDL_ClearAudioStream(h->audio); SDL_ResumeAudioStreamDevice(h->audio); }
  sv_host_apply_audio(h);
}

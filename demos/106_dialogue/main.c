// Demo 106 — dialogue text box (k64/textbox.h) driven by a baked dialogue graph (k64/dlg.h).
// Two characters talk, the second one asks a question with three choices. The box is skinned with
// textured widgets only (skin atlas + portraits, procedural art from make_skin.py), recorded into a
// kgfx list and drawn by the RSP; the text is one font batch.
//
// An autopilot plays it: it completes a page with A, fast-forwards the next one holding A, waits on
// the blinking arrow, moves the cursor down and up and picks the first choice. When the walk ends
// at the expected node it prints "[106] dialogue PASS". Touch any button and the pad plays instead.
#include <k64/k64.h>
#include <k64/font.h>
#include <k64/textbox.h>

extern u8 t_skin[], t_portraits[], lato14[], dlg_demo[];

static u64 list_buf[256] K64_ALIGN(16);
static u8 text_mem[16384] K64_ALIGN(16);
static k64_textbuf_t text_buf;

static k64_font_t font;
static k64_tex_t skin, portraits;
static k64_dlg_t dlg;
static k64_textbox_t tb;
static k64_dlg_flags_t flags;

static const k64_texrect_t portrait_rect[2] = { { 0, 0, 32, 32 }, { 32, 0, 32, 32 } };

typedef struct { u16 pressed, held; } keys_t;

// The scripted player: A completes the first page, the second is fast-forwarded by holding A, the
// arrow blinks a while, then the cursor goes down and up and A picks the first choice.
static keys_t autopilot(const k64_textbox_t *t) {
  static u32 age, last = 99, typed_pages;
  keys_t k = { 0, 0 };
  if ((u32)t->state != last) {
    last = (u32)t->state;
    age = 0;
    if (t->state == K64_TB_TYPING) typed_pages++;
  }
  age++;
  switch (t->state) {
    case K64_TB_TYPING:
      if (typed_pages & 1) {
        if (age == 30) k.pressed = k.held = K64_PAD_A;
      } else if (age > 8) {
        k.held = K64_PAD_A;
      }
      break;
    case K64_TB_WAIT:
      if (age == 45) k.pressed = k.held = K64_PAD_A;
      break;
    case K64_TB_CHOICE:
      if (age == 25) k.pressed = k.held = K64_PAD_DOWN;
      if (age > 25 && age < 31) k.held = K64_PAD_DOWN;
      if (age == 50) k.pressed = k.held = K64_PAD_UP;
      if (age > 50 && age < 56) k.held = K64_PAD_UP;
      if (age == 75) k.pressed = k.held = K64_PAD_A;
      break;
    default: break;
  }
  return k;
}

static void enter(const k64_dlg_node_t *n) {
  const char *pn = k64_dlg_str(&dlg, n->portrait);
  int who = !__builtin_strcmp(pn, "tom");
  k64_textbox_set_portrait(&tb, &portraits, &portrait_rect[who]);
  k64_textbox_open_node(&tb, &dlg, n);
  k64_dlg_apply(&dlg, n, -1, &flags);
}

// Walk checks: the nodes visited, in order, and the flags set along the way.
static const char *const expect[] = { "intro", "ask", "yes_node", "end_yes" };

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  if (!k64_font_from_blob(&font, lato14)) k64_panic("106: bad font");
  if (!k64_tex_from_blob(&skin, t_skin) || !k64_tex_from_blob(&portraits, t_portraits)) k64_panic("106: bad texture");
  if (!k64_dlg_load(&dlg, dlg_demo)) k64_panic("106: bad dialogue");
  k64_textbuf_init(&text_buf, text_mem, sizeof text_mem);
  k64_font_set_shadow(1, 1, 0x000000B0);
  k64_font_set_palette(1, 0xFFD060FF);       // code 2 (slot 1) gold
  k64_font_set_palette(2, 0x80E0FFFF);       // code 3 (slot 2) cyan

  k64_textbox_cfg_t cfg = {
    .font = &font,
    .skin = { .tex = &skin, .panel = { 0, 0, 40, 32 }, .corner = 8, .tab = { 40, 0, 24, 16 }, .tab_corner = 5,
              .arrow = { 40, 16, 8, 8 }, .cursor = { 48, 16, 8, 8 } },
    .x = 16, .y = 148, .w = 288, .h = 76, .pad_x = 10, .pad_y = 8, .lines = 3, .speed = 12,
    .col_text = 0xF4F4FFFF, .col_name = 0xFFE090FF, .col_choice = 0xC8D0F0FF, .col_select = 0xFFE060FF,
  };
  k64_textbox_init(&tb, &cfg);

  // Hashed ids resolve to the baked nodes.
  u32 fails = 0;
  for (u32 i = 0; i < K64_ARRAY_LEN(expect); i++)
    if (!k64_dlg_node(&dlg, expect[i])) fails++;
  if (k64_dlg_node(&dlg, "no_such_node")) fails++;
  if (k64_dlg_node_at(&dlg, 0) != k64_dlg_node(&dlg, "intro")) fails++;

  const k64_dlg_node_t *node = k64_dlg_node_at(&dlg, 0);
  int visited[16], nvisit = 0;
  bool saw_wait = false, saw_choice = false, reported = false, touched = false;
  u32 frames_drawn = 0, cpu_sum = 0, cpu_max = 0, tot_sum = 0, tot_max = 0;
  u32 restart_at = 0;
  enter(node);
  if (tb.npages < 2) fails++;                  // the first node has a page break

  for (u32 frame = 0;; frame++) {
    k64_pad_poll();
    const k64_pad_t *pad = &k64_pads[0];
    if (pad->held) touched = true;
    keys_t k = touched ? (keys_t){ pad->pressed, pad->held } : autopilot(&tb);

    if (node) {
      k64_textbox_state_t st = k64_textbox_update(&tb, k.pressed, k.held);
      if (st == K64_TB_WAIT) saw_wait = true;
      if (st == K64_TB_CHOICE) saw_choice = true;
      if (st == K64_TB_DONE) {
        int picked = k64_textbox_choice(&tb);
        if (nvisit < 16) visited[nvisit++] = k64_dlg_index(&dlg, node);
        k64_dlg_apply(&dlg, node, picked, &flags);
        node = k64_dlg_follow(&dlg, node, picked);
        if (node) {
          enter(node);
        } else {
          // End of the walk: it must be the path of the scripted choices.
          bool ok = nvisit == (int)K64_ARRAY_LEN(expect);
          for (int i = 0; ok && i < nvisit; i++) ok = k64_dlg_node(&dlg, expect[i]) == k64_dlg_node_at(&dlg, visited[i]);
          ok = ok && k64_dlg_flag_get(&flags, k64_dlg_flag_index(&dlg, "helped")) &&
               k64_dlg_flag_get(&flags, k64_dlg_flag_index(&dlg, "quest")) && saw_wait && saw_choice && !fails;
          if (!touched && !reported) {
            u32 n = frames_drawn ? frames_drawn : 1;
            k64_printf("[106] draw cost: cpu record avg %u us max %u us; record + RSP/RDP run avg %u us max %u us (%u frames)\n",
                       cpu_sum / n, cpu_max, tot_sum / n, tot_max, frames_drawn);
            k64_printf("[106] dialogue %s\n", ok ? "PASS" : "FAIL");
            reported = true;
          }
          restart_at = frame + 120;
        }
      }
    } else if (frame >= restart_at) {
      node = k64_dlg_node_at(&dlg, 0);           // play it again
      nvisit = 0;
      flags = (k64_dlg_flags_t){ { 0, 0 } };
      enter(node);
    }

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
    k64_rdp_clear(k64_rgba16(52, 84, 70, 255) * 0x10001u, false);

    k64_kgfx_list_t l;
    u32 t0 = k64_count();
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_textbuf_reset(&text_buf);
    k64_font_target(&l, &text_buf);
    k64_textbox_draw(&tb);
    k64_font_target(NULL, NULL);
    k64_kgfx_end(&l);
    u32 t1 = k64_count();
    k64_kgfx_run(&l);
    u32 st = k64_kgfx_wait();
    u32 t2 = k64_count();
    k64_ui_begin();
    if (st) k64_printf("[106] kgfx status %x\n", st);
    if (tb.state != K64_TB_DONE && !reported) {
      u32 cpu = K64_US(t1 - t0), tot = K64_US(t2 - t0);
      cpu_sum += cpu; tot_sum += tot; frames_drawn++;
      if (cpu > cpu_max) cpu_max = cpu;
      if (tot > tot_max) tot_max = tot;
    }
    k64_rdp_wait_idle();
    k64_display_show(fb);
  }
}

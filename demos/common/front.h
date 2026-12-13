// Front end of the 1xx showcase demos: a title screen over the running attract scene, menu
// pages described by data, briefing / result cards and a pause menu. The game keeps running
// behind every screen (autopilot); while one is up the game gets an empty pad.
//
//   static const fe_item_t main_items[] = {
//     { "CAMPAIGN", .act = FE_PAGE(1) },
//     { "DIFFICULTY", .opts = diff_names, .n = 3, .val = &diff },
//     { "OPTIONS", .act = FE_OPTIONS },                      // opens the showcase menu (L)
//   };
//   static const fe_page_t pages[] = { { "MAIN MENU", main_items, 3 }, ... };
//   fe_init(&(fe_cfg_t){ .title = "GAME NAME", .tag = "...", .big = &f_title, .body = &f_menu,
//                        .pages = pages, .npages = 2, .accent = 0xE0A030FF });
//   loop:
//     const k64_pad_t *pad = sc_pad(&k64_pads[0]);
//     int act = fe_update(&pad);           // pad is emptied while a screen is up
//     switch (act) { case ACT_START: ...; fe_play(); break; case FE_QUIT: ... back to attract }
//     ... game, other pads: fe_playing() ? &k64_pads[p] : fe_none ...
//     HUD, then fe_draw(); sc_overlay();
//
// Pads: up / down select, left / right (or A) change a choice, A runs an action, B goes back a
// page (from the first page to the title), START on the title opens the first page and in play
// opens the pause menu (RESUME / RESTART / QUIT TO TITLE).
#pragma once
#include <k64/k64.h>
#include <k64/font.h>

enum { FE_TITLE, FE_MENU, FE_CARD, FE_PLAY, FE_PAUSE };

// Actions returned by fe_update. The demo's own start at FE_USER.
enum { FE_NONE = 0, FE_RESTART, FE_QUIT, FE_OPTIONS_CLOSED, FE_USER = 16 };
#define FE_PAGE(p)  (0x1000 | (p))   // item action: open page p
#define FE_BACK     0x2000           // item action: back one page
#define FE_OPTIONS  0x2001           // item action: open the showcase options menu

typedef struct {
  const char *label;
  const char *const *opts;           // choice: n names (or name()), value in *val; NULL: action
  int n;
  int *val;
  const char *(*name)(int v);        // choice names computed by the demo (instead of opts)
  int (*count)(void);                // choice count computed by the demo (instead of n)
  int act;                           // action: FE_PAGE(p), FE_BACK, FE_OPTIONS or a demo id
  const char *help;                  // shown at the bottom while the item is selected
  bool (*on)(void);                  // NULL: always enabled; false: greyed out and skipped
} fe_item_t;

typedef struct {
  const char *title;
  const fe_item_t *items;
  int n;
} fe_page_t;

typedef struct {
  const char *title, *tag;           // big title and the line under it
  const char *footer;                // bottom line of the title screen (NULL: default)
  const k64_font_t *big, *body;      // title font and menu font
  const fe_page_t *pages;
  int npages;
  u32 accent;                        // highlight colour 0xRRGGBBAA
  u32 w, h;                          // screen size
} fe_cfg_t;

extern const k64_pad_t fe_none;      // an empty pad, for the other players while a screen is up

void fe_init(const fe_cfg_t *c);
// One frame of input: may replace *pad with an empty pad; returns an action or FE_NONE.
int fe_update(const k64_pad_t **pad);
// The current screen, drawn over the HUD (RDP ring, any modes; leaves them forgotten).
void fe_draw(void);
// Close every screen and give the game the pad.
void fe_play(void);
// Back to the title screen (the demo restarts its attract game itself).
void fe_title(void);
// Open a page (a page index), e.g. after a card.
void fe_page(int p);
// A card: heading, word-wrapped body and a prompt. A returns act_a, B returns act_b
// (FE_NONE: back to the page under the card).
void fe_card(const char *head, const char *body, int act_a, int act_b);
// Choice rows for the pause menu, between RESUME and RESTART (items with opts / n / val; left /
// right change *val at once, the game stays visible behind a lighter dim). NULL / 0: none.
void fe_pause_extra(const fe_item_t *items, int n);
int fe_state(void);
K64_INLINE bool fe_playing(void) { return fe_state() == FE_PLAY; }

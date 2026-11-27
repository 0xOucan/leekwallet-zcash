/**
 * The RP2350 touch board's look. See look.h.
 */
#include "look.h"

#include <ctype.h>
#include <string.h>

/* 0xRRGGBB to RGB565. tools/look/check_contrast.py reads the HEX() values
 * below by their field names and checks their WCAG contrast. */
#define HEX(v) PANEL_RGB565(((v) >> 16) & 0xFF, ((v) >> 8) & 0xFF, (v) & 0xFF)

/*
 * Against the background (#08120B), as WCAG 2 contrast ratios (as written;
 * after RGB565 rounding they are a little higher):
 *   text   #E8EDE9  16.1:1     accent/ok/good  #39FF7A  14.3:1
 *   dim    #909A91   6.6:1     warn            #F4B728  10.6:1
 *   danger #FF7070   7.1:1     selection text  #08120B on #39FF7A, 14.3:1
 * Every text colour is over 4.5:1 (AA), all but dim over 7:1 (AAA).
 */
static PanelPalette pal;
static bool pal_built;

const PanelPalette *look_palette(void)
{
    if (pal_built) return &pal;
    /* The QR, picture and grey ramp stay as panel-color.c has them. */
    pal = *panel_color_palette();
    pal.bg                      = HEX(0x08120B);   /* bg: --panel */
    pal.fg[OLED_ROLE_AUTO]      = HEX(0xE8EDE9);   /* text */
    pal.fg[OLED_ROLE_TEXT]      = HEX(0xE8EDE9);   /* text */
    pal.fg[OLED_ROLE_DIM]       = HEX(0x909A91);   /* dim */
    pal.fg[OLED_ROLE_ACCENT]    = HEX(0x39FF7A);   /* accent: --green */
    pal.fg[OLED_ROLE_WARN]      = HEX(0xF4B728);   /* warn: --yellow, Zcash */
    pal.fg[OLED_ROLE_OK]        = HEX(0x39FF7A);   /* ok */
    pal.fg[OLED_ROLE_DANGER]    = HEX(0xFF7070);   /* danger: --red */
    pal.fg[OLED_ROLE_GOOD]      = HEX(0x39FF7A);   /* good */
    pal.select_bg               = HEX(0x39FF7A);   /* select_bg: .btn:hover */
    pal.select_fg               = HEX(0x08120B);   /* select_fg */
    pal.rule                    = HEX(0x1F5A38);   /* rule: --line */
    pal_built = true;
    return &pal;
}

static const LookColors COLORS = {
    .face    = HEX(0x0C1A10),   /* face: --panel-2 */
    .edge    = HEX(0x20C45A),   /* edge: --green-2 */
    .line    = HEX(0x1F5A38),   /* line: --line */
    .pressed = HEX(0x20C45A),   /* pressed: --green-2 */
    .glow    = HEX(0x16542A),   /* glow: --green at 28% over the background */
    .key     = HEX(0xECFFF0),   /* key: logo-anim.ts KEY */
    .spark   = HEX(0xFFEB96),   /* spark: .key-spark */
};

const LookColors *look_colors(void) { return &COLORS; }

/* ------------------------------------------------------------- icons */

/* Words at the start of a label, and the icon they get. First match wins. */
static const struct { const char *words; LookIcon icon; } ICON_WORDS[] = {
    {"receive", LOOK_ICON_RECEIVE},
    {"sign", LOOK_ICON_SEND},
    {"send", LOOK_ICON_SEND},
    {"pin", LOOK_ICON_KEY},
    {"view key", LOOK_ICON_KEY},
    {"change pin", LOOK_ICON_KEY},
    {"unlock", LOOK_ICON_KEY},
    {"seed", LOOK_ICON_SEED},
    {"show seed", LOOK_ICON_SEED},
    {"temp seed", LOOK_ICON_SEED},
    {"end temp seed", LOOK_ICON_SEED},
    {"new wallet", LOOK_ICON_SEED},
    {"import wallet", LOOK_ICON_SEED},
    {"select wallet", LOOK_ICON_POT},
    {"wallet info", LOOK_ICON_INFO},
    {"settings", LOOK_ICON_SETTINGS},
    {"about", LOOK_ICON_INFO},
    {"scan", LOOK_ICON_QR},
    {"qr", LOOK_ICON_QR},
    {"check address", LOOK_ICON_QR},
    {"back", LOOK_ICON_BACK},
    {"lock", LOOK_ICON_LOCK},
    {"auto lock", LOOK_ICON_CLOCK},
    {"screen", LOOK_ICON_SCREEN},
    {"display", LOOK_ICON_SCREEN},
    {"language", LOOK_ICON_LANGUAGE},
    {"camera", LOOK_ICON_CAMERA},
    {"wipe", LOOK_ICON_WIPE},
    {"firmware", LOOK_ICON_CHIP},
    {"sd card", LOOK_ICON_SDCARD},
    {"leekwallet", LOOK_ICON_POT},
};

/* `label` starts with `words`, then ends or goes on after a space. */
static bool starts_with_words(const char *label, const char *words)
{
    size_t i = 0;
    for (; words[i]; i++) {
        if (tolower((unsigned char)label[i]) != words[i]) return false;
    }
    return label[i] == '\0' || label[i] == ' ';
}

LookIcon look_icon_for(const char *label)
{
    if (!label) return LOOK_ICON_NONE;
    while (*label == ' ') label++;
    /* The longest match, so "Auto lock" is a clock and not a padlock. */
    LookIcon best = LOOK_ICON_NONE;
    size_t best_len = 0;
    for (size_t i = 0; i < sizeof ICON_WORDS / sizeof ICON_WORDS[0]; i++) {
        const size_t n = strlen(ICON_WORDS[i].words);
        if (n > best_len && starts_with_words(label, ICON_WORDS[i].words)) {
            best = ICON_WORDS[i].icon;
            best_len = n;
        }
    }
    return best;
}

bool look_icon_danger(LookIcon icon) { return icon == LOOK_ICON_WIPE; }

/*
 * ps3recomp - controller glyphs for PS3 button prompts (non-Windows hosts)
 *
 * pad_prompt_art_render for hosts without GDI. Draws the Steam Deck / Xbox
 * layout where the game shows a PS3 glyph: Cross A, Circle B, Square X,
 * Triangle Y (in their Xbox colours, on the game's own dark button), L1/R1
 * LB/RB, L2/R2 LT/RT, SELECT the View button, START the Menu button. The
 * D-pad and stick glyphs are kept: the Deck has both. Letters are a small
 * stroke font, anti-aliased by 4x4 supersampling; no fonts, no libraries.
 */
#if defined(PS3RECOMP_PROMPT_ART) && !defined(_WIN32)
#include "pad_prompt_art.h"

#include <math.h>
#include <string.h>

typedef struct { float x0, y0, x1, y1; } Seg;

#define SEG_MAX 64
typedef struct { Seg s[SEG_MAX]; int n; } Path;

static void path_line(Path* p, float x0, float y0, float x1, float y1)
{
    if (p->n < SEG_MAX) { Seg* s = &p->s[p->n++]; s->x0 = x0; s->y0 = y0; s->x1 = x1; s->y1 = y1; }
}

/* Half circle on the right of (cx, cy), from its top to its bottom. */
static void path_bowl(Path* p, float ox, float oy, float sc, float cx, float cy, float r)
{
    const int n = 8;
    for (int i = 0; i < n; i++) {
        const float a0 = -1.5707963f + 3.1415927f * (float)i / n;
        const float a1 = -1.5707963f + 3.1415927f * (float)(i + 1) / n;
        path_line(p, ox + sc * (cx + r * cosf(a0)), oy + sc * (cy + r * sinf(a0)),
                     ox + sc * (cx + r * cosf(a1)), oy + sc * (cy + r * sinf(a1)));
    }
}

/* Letter advance (in letter heights) and its strokes, in a box sc high at (ox, oy). */
static float glyph_width(char c)
{
    switch (c) {
    case 'L': return 0.50f;
    case 'B': case 'R': return 0.62f;
    default: return 0.68f;
    }
}

static void path_glyph(Path* p, char c, float ox, float oy, float sc)
{
#define L(a, b, c2, d) path_line(p, ox + sc * (a), oy + sc * (b), ox + sc * (c2), oy + sc * (d))
    switch (c) {
    case 'A': L(0, 1, 0.34f, 0); L(0.34f, 0, 0.68f, 1); L(0.13f, 0.64f, 0.55f, 0.64f); break;
    case 'B':
        L(0, 0, 0, 1); L(0, 0, 0.36f, 0); L(0, 0.47f, 0.38f, 0.47f); L(0, 1, 0.38f, 1);
        path_bowl(p, ox, oy, sc, 0.36f, 0.235f, 0.235f);
        path_bowl(p, ox, oy, sc, 0.38f, 0.735f, 0.265f);
        break;
    case 'X': L(0, 0, 0.68f, 1); L(0.68f, 0, 0, 1); break;
    case 'Y': L(0, 0, 0.34f, 0.5f); L(0.68f, 0, 0.34f, 0.5f); L(0.34f, 0.5f, 0.34f, 1); break;
    case 'L': L(0, 0, 0, 1); L(0, 1, 0.50f, 1); break;
    case 'T': L(0, 0, 0.68f, 0); L(0.34f, 0, 0.34f, 1); break;
    case 'R':
        L(0, 0, 0, 1); L(0, 0, 0.36f, 0); L(0, 0.5f, 0.36f, 0.5f);
        path_bowl(p, ox, oy, sc, 0.36f, 0.25f, 0.25f);
        L(0.30f, 0.5f, 0.62f, 1);
        break;
    default: break;
    }
#undef L
}

/* Text of letters, centred on (cx, cy), letters h high. */
static void path_text(Path* p, const char* t, float cx, float cy, float h)
{
    const float gap = 0.22f;
    float w = 0;
    for (const char* q = t; *q; q++) w += glyph_width(*q) + (q[1] ? gap : 0);
    float x = cx - 0.5f * w * h;
    for (const char* q = t; *q; q++) {
        path_glyph(p, *q, x, cy - 0.5f * h, h);
        x += (glyph_width(*q) + gap) * h;
    }
}

static float seg_dist2(const Seg* s, float x, float y)
{
    const float dx = s->x1 - s->x0, dy = s->y1 - s->y0;
    const float l2 = dx * dx + dy * dy;
    float t = l2 > 0 ? ((x - s->x0) * dx + (y - s->y0) * dy) / l2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    const float ex = x - (s->x0 + t * dx), ey = y - (s->y0 + t * dy);
    return ex * ex + ey * ey;
}

static int path_hit(const Path* p, float x, float y, float half)
{
    const float h2 = half * half;
    for (int i = 0; i < p->n; i++)
        if (seg_dist2(&p->s[i], x, y) <= h2) return 1;
    return 0;
}

/* Rounded rectangle (x0, y0)-(x1, y1), corner radius r. */
static int rrect_hit(float x, float y, float x0, float y0, float x1, float y1, float r)
{
    if (x < x0 || x > x1 || y < y0 || y > y1) return 0;
    const float cx = x < x0 + r ? x0 + r : x > x1 - r ? x1 - r : x;
    const float cy = y < y0 + r ? y0 + r : y > y1 - r ? y1 - r : y;
    return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
}

/* Straight-alpha "over" of colour c with coverage a onto pixel d. */
static void blend(uint8_t* d, const float c[3], float a)
{
    if (a <= 0) return;
    const float da = d[3] / 255.0f;
    const float oa = a + da * (1 - a);
    if (oa <= 0) return;
    for (int k = 0; k < 3; k++) {
        const float v = (c[k] * a + d[k] / 255.0f * da * (1 - a)) / oa;
        d[k] = (uint8_t)(v * 255.0f + 0.5f);
    }
    d[3] = (uint8_t)(oa * 255.0f + 0.5f);
}

#define SS 4

/* A face button in the square (bx, by, s): the game's dark disc redrawn
 * over the PS3 symbol, then the letter. The game's rim and glow are kept. */
static void draw_face(uint8_t* rgba, int w, int h, int bx, int by, int s, char letter,
                      const float col[3])
{
    const float cx = bx + 0.5f * s, cy = by + 0.5f * s, r = 0.385f * s;
    Path p; p.n = 0;
    char t[2] = { letter, 0 };
    path_text(&p, t, cx, cy, 0.42f * s);
    const float half = 0.05f * s;
    for (int y = by; y < by + s && y < h; y++)
        for (int x = bx; x < bx + s && x < w; x++) {
            int disc = 0, ink = 0;
            for (int sy = 0; sy < SS; sy++)
                for (int sx = 0; sx < SS; sx++) {
                    const float fx = x + (sx + 0.5f) / SS, fy = y + (sy + 0.5f) / SS;
                    if ((fx - cx) * (fx - cx) + (fy - cy) * (fy - cy) <= r * r) disc++;
                    if (path_hit(&p, fx, fy, half)) ink++;
                }
            if (!disc) continue;
            uint8_t* d = rgba + 4 * ((size_t)y * w + x);
            const float g = (y - (cy - r)) / (2 * r);         /* 0 top .. 1 bottom */
            const float fill[3] = { 0.16f - 0.12f * g, 0.18f - 0.13f * g, 0.21f - 0.15f * g };
            blend(d, fill, (float)disc / (SS * SS));
            blend(d, col, (float)ink / (SS * SS));
        }
}

/* A shoulder / system button: a dark rounded plate over the whole cell,
 * with a label (LB, RT) or an icon (View, Menu). */
static void draw_plate(uint8_t* rgba, int w, int h, const char* label, int icon)
{
    const float pad = 1.5f;
    const float x0 = pad, y0 = pad + 0.06f * h, x1 = w - pad, y1 = h - pad - 0.06f * h;
    const float r = 0.30f * (y1 - y0), ph = y1 - y0;
    Path p; p.n = 0;
    float half;
    const float cx = 0.5f * w, cy = 0.5f * (y0 + y1);
    if (icon == 1) {                       /* View: two overlapping windows */
        const float u = 0.22f * ph;
        const float ax = cx - 1.3f * u, ay = cy - 1.1f * u;
        path_line(&p, ax + 0.9f * u, ay, ax + 2.6f * u, ay);
        path_line(&p, ax + 2.6f * u, ay, ax + 2.6f * u, ay + 1.4f * u);
        path_line(&p, ax, ay + 0.8f * u, ax + 1.8f * u, ay + 0.8f * u);
        path_line(&p, ax + 1.8f * u, ay + 0.8f * u, ax + 1.8f * u, ay + 2.4f * u);
        path_line(&p, ax + 1.8f * u, ay + 2.4f * u, ax, ay + 2.4f * u);
        path_line(&p, ax, ay + 2.4f * u, ax, ay + 0.8f * u);
        path_line(&p, ax + 0.9f * u, ay, ax + 0.9f * u, ay + 0.8f * u);
        half = 0.05f * ph;
    } else if (icon == 2) {                /* Menu: three bars */
        const float u = 0.36f * ph;
        for (int i = -1; i <= 1; i++)
            path_line(&p, cx - 0.5f * u, cy + i * 0.42f * u, cx + 0.5f * u, cy + i * 0.42f * u);
        half = 0.05f * ph;
    } else {
        path_text(&p, label, cx, cy, 0.46f * ph);
        half = 0.055f * ph;
    }
    const float ink[3] = { 0.94f, 0.95f, 0.97f };
    const float rim[3] = { 0.55f, 0.59f, 0.66f };
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int in = 0, inner = 0, hit = 0;
            for (int sy = 0; sy < SS; sy++)
                for (int sx = 0; sx < SS; sx++) {
                    const float fx = x + (sx + 0.5f) / SS, fy = y + (sy + 0.5f) / SS;
                    if (rrect_hit(fx, fy, x0, y0, x1, y1, r)) in++;
                    if (rrect_hit(fx, fy, x0 + 1.2f, y0 + 1.2f, x1 - 1.2f, y1 - 1.2f, r - 1.2f)) inner++;
                    if (path_hit(&p, fx, fy, half)) hit++;
                }
            uint8_t* d = rgba + 4 * ((size_t)y * w + x);
            d[0] = 0x10; d[1] = 0x13; d[2] = 0x18; d[3] = 0;   /* transparent, plate colour */
            if (!in) continue;
            const float g = (y - y0) / ph;
            const float fill[3] = { 0.20f - 0.15f * g, 0.22f - 0.16f * g, 0.26f - 0.19f * g };
            blend(d, rim, (float)in / (SS * SS));
            blend(d, fill, (float)inner / (SS * SS));
            blend(d, ink, (float)hit / (SS * SS));
        }
}

int pad_prompt_art_render(const PadPromptArtSpec* spec, const PadPromptLabels* labels,
                          int w, int h, uint8_t* rgba)
{
    (void)labels;
    if (!spec || !rgba || w <= 0 || h <= 0) return -1;
    static const float k_green[3]  = { 0.42f, 0.78f, 0.29f };
    static const float k_red[3]    = { 0.91f, 0.29f, 0.25f };
    static const float k_blue[3]   = { 0.27f, 0.58f, 0.95f };
    static const float k_yellow[3] = { 0.96f, 0.78f, 0.22f };
    char letter = 0;
    const float* col = NULL;
    switch (spec->button) {
    case PAD_PROMPT_CROSS:    letter = 'A'; col = k_green;  break;
    case PAD_PROMPT_CIRCLE:   letter = 'B'; col = k_red;    break;
    case PAD_PROMPT_SQUARE:   letter = 'X'; col = k_blue;   break;
    case PAD_PROMPT_TRIANGLE: letter = 'Y'; col = k_yellow; break;
    default: break;
    }
    switch (spec->style) {
    case PAD_PROMPT_STYLE_KEY:
        if (!letter) return 1;
        draw_face(rgba, w, h, (w - (w < h ? w : h)) / 2, (h - (w < h ? w : h)) / 2,
                  w < h ? w : h, letter, col);
        return 0;
    case PAD_PROMPT_STYLE_KEY_TEXT:      /* the glyph is the left square; the caption stays */
        if (!letter) return 1;
        draw_face(rgba, w, h, 0, 0, h, letter, col);
        return 0;
    case PAD_PROMPT_STYLE_PLATE:
        switch (spec->button) {
        case PAD_PROMPT_L1: draw_plate(rgba, w, h, "LB", 0); return 0;
        case PAD_PROMPT_R1: draw_plate(rgba, w, h, "RB", 0); return 0;
        case PAD_PROMPT_L2: draw_plate(rgba, w, h, "LT", 0); return 0;
        case PAD_PROMPT_R2: draw_plate(rgba, w, h, "RT", 0); return 0;
        case PAD_PROMPT_SELECT: draw_plate(rgba, w, h, "", 1); return 0;
        case PAD_PROMPT_START:  draw_plate(rgba, w, h, "", 2); return 0;
        default: return 1;
        }
    default:
        return 1;                        /* D-pad and sticks: the Deck has both */
    }
}

/* ---- the game's Controls page: one 1280x720 picture with a PS3 controller --- */

static const float k_line[3] = { 0.66f, 0.68f, 0.72f };
static const float k_ink[3]  = { 0.96f, 0.96f, 0.97f };

/* Draws a path's strokes over the picture. */
static void draw_path(uint8_t* rgba, int w, int h, const Path* p, float half, const float col[3])
{
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < p->n; i++) {
        const Seg* q = &p->s[i];
        x0 = fminf(x0, fminf(q->x0, q->x1)); x1 = fmaxf(x1, fmaxf(q->x0, q->x1));
        y0 = fminf(y0, fminf(q->y0, q->y1)); y1 = fmaxf(y1, fmaxf(q->y0, q->y1));
    }
    if (!p->n) return;
    for (int y = (int)(y0 - half) - 1; y <= (int)(y1 + half) + 1; y++)
        for (int x = (int)(x0 - half) - 1; x <= (int)(x1 + half) + 1; x++) {
            if (x < 0 || y < 0 || x >= w || y >= h) continue;
            int ink = 0;
            for (int k = 0; k < SS * SS; k++)
                ink += path_hit(p, x + (k % SS + 0.5f) / SS, y + (k / SS + 0.5f) / SS, half);
            blend(rgba + 4 * ((size_t)y * w + x), col, (float)ink / (SS * SS));
        }
}

/* A rounded rectangle's outline; r = half its size makes a circle. */
static void path_rrect(Path* p, float x0, float y0, float x1, float y1, float r)
{
    const float cx[4] = { x1 - r, x1 - r, x0 + r, x0 + r }, cy[4] = { y0 + r, y1 - r, y1 - r, y0 + r };
    float px = x0 + r, py = y0;
    for (int c = 0; c < 4; c++)
        for (int i = 0; i <= 8; i++) {
            const float a = 1.5707963f * ((float)(c - 1) + (float)i / 8);
            const float x = cx[c] + r * cosf(a), y = cy[c] + r * sinf(a);
            path_line(p, px, py, x, y);
            px = x; py = y;
        }
    path_line(p, px, py, x0 + r, y0);
}

static void draw_rrect(uint8_t* rgba, int w, int h, float x0, float y0, float x1, float y1, float r, float half)
{
    Path p; p.n = 0;
    path_rrect(&p, x0, y0, x1, y1, r);
    draw_path(rgba, w, h, &p, half, k_line);
}

static void draw_text(uint8_t* rgba, int w, int h, const char* t, float cx, float cy, float size,
                      float half, const float col[3])
{
    Path p; p.n = 0;
    path_text(&p, t, cx, cy, size);
    draw_path(rgba, w, h, &p, half, col);
}

/* Fills a rectangle with the background beside it, row by row. What is almost
 * that already stays, so that no edge shows. */
static void wipe(uint8_t* rgba, int w, int x0, int y0, int x1, int y1, int left, int right)
{
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            for (int k = 0; k < 4; k++) {
                const int a = rgba[4 * ((size_t)y * w + left) + k], b = rgba[4 * ((size_t)y * w + right) + k];
                const uint8_t v = (uint8_t)(a + (b - a) * (x - x0) / (x1 - x0));
                uint8_t* d = &rgba[4 * ((size_t)y * w + x) + k];
                if (*d > v + 2 || *d + 2 < v) *d = v;
            }
}

static void copy_rect(uint8_t* rgba, int w, const uint8_t* from, int x0, int y0, int x1, int y1, int dx, int dy)
{
    for (int y = y0; y < y1; y++)
        memcpy(rgba + 4 * ((size_t)(y + dy) * w + x0 + dx), from + 4 * ((size_t)y * w + x0), 4 * (size_t)(x1 - x0));
}

static void draw_menu_icon(uint8_t* rgba, int w, int h, float cx, float cy, float u, float half, const float col[3])
{
    Path p; p.n = 0;
    for (int i = -1; i <= 1; i++) path_line(&p, cx - u, cy + 0.75f * u * i, cx + u, cy + 0.75f * u * i);
    draw_path(rgba, w, h, &p, half, col);
}

static void draw_view_icon(uint8_t* rgba, int w, int h, float cx, float cy, float u, float half, const float col[3])
{
    Path p; p.n = 0;
    const float x = cx - u, y = cy - 0.85f * u;
    path_line(&p, x + 0.6f * u, y, x + 2 * u, y);
    path_line(&p, x + 2 * u, y, x + 2 * u, y + 1.1f * u);
    path_line(&p, x + 0.6f * u, y, x + 0.6f * u, y + 0.3f * u);
    path_line(&p, x + 2 * u, y + 1.1f * u, x + 1.7f * u, y + 1.1f * u);
    path_rrect(&p, x, y + 0.6f * u, x + 1.4f * u, y + 1.7f * u, 0.05f * u);
    draw_path(rgba, w, h, &p, half, col);
}

/* rgba: the English page, 1280x720; before: a copy of it. */
void pad_prompt_controls_page(uint8_t* rgba, const uint8_t* before)
{
    const int w = 1280, h = 720;
    static const float green[3] = { 0.42f, 0.78f, 0.29f }, red[3]    = { 0.91f, 0.29f, 0.25f };
    static const float blue[3]  = { 0.27f, 0.58f, 0.95f }, yellow[3] = { 0.96f, 0.78f, 0.22f };
    /* The list: rows 38 apart, the first one's middle at y 107. */
    static const struct { int row, x; const char* text; } names[] = {
        { 0, 424, "B" }, { 1, 470, "B" }, { 2, 470, "Y" }, { 3, 424, "Y" }, { 4, 424, "A" }, { 5, 424, "X" },
        { 6, 425, "RB" }, { 7, 425, "LB" },
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        const int y = 107 + 38 * names[i].row, half = 12;
        wipe(rgba, w, names[i].x - half, y - 13, names[i].x + half + 1, y + 13, 407, 530);
        draw_text(rgba, w, h, names[i].text, (float)names[i].x, y + 0.5f, 13.5f, 1.05f, k_ink);
    }
    for (int i = 12; i <= 13; i++) {                /* START, SELECT: the icon, and "Button" of the first row */
        const int y = 107 + 38 * i;
        wipe(rgba, w, 411, y - 13, 492, y + 13, 407, 530);
        copy_rect(rgba, w, before, 437, 107 - 12, 501, 107 + 12, 0, 38 * i);
        if (i == 12) draw_menu_icon(rgba, w, h, 424, y + 0.5f, 7.5f, 1.0f, k_ink);
        else         draw_view_icon(rgba, w, h, 424, y + 0.5f, 7.5f, 0.9f, k_ink);
    }
    draw_face(rgba, w, h, 1045, 625, 45, 'B', red);

    /* The controller becomes a Steam Deck. */
    wipe(rgba, w, 660, 192, 1130, 516, 655, 1135);
    const float mid = 895;
    draw_rrect(rgba, w, h, 636, 262, 1154, 470, 46, 0.9f);
    draw_rrect(rgba, w, h, 768, 283, 1022, 446, 5, 0.8f);
    for (int side = -1; side <= 1; side += 2) {
#define AT(d) (mid + side * (d))
#define BOX(a, b) fminf(AT(a), AT(b)), fmaxf(AT(a), AT(b))
        const float pad0 = fminf(AT(142), AT(204)), pad1 = fmaxf(AT(142), AT(204));
        draw_rrect(rgba, w, h, pad0, 364, pad1, 426, 8, 0.8f);                                /* trackpad */
        draw_rrect(rgba, w, h, AT(163) - 24, 295, AT(163) + 24, 343, 24, 0.9f);               /* stick */
        draw_rrect(rgba, w, h, AT(163) - 16, 303, AT(163) + 16, 335, 16, 0.7f);
        draw_rrect(rgba, w, h, AT(196) - 11, 273, AT(196) + 11, 286, 6, 0.7f);                /* View, Menu */
        draw_rrect(rgba, w, h, AT(173) - 14, 438, AT(173) + 14, 451, 6, 0.7f);                /* STEAM, ... */
        draw_rrect(rgba, w, h, AT(212) - 34, 236, AT(212) + 34, 258, 7, 0.8f);                /* bumper */
        draw_rrect(rgba, w, h, AT(212) - 28, 206, AT(212) + 28, 232, 9, 0.8f);                /* trigger */
        draw_text(rgba, w, h, side < 0 ? "LB" : "RB", AT(212), 247, 10, 0.85f, k_ink);
        draw_text(rgba, w, h, side < 0 ? "LT" : "RT", AT(212), 219, 10, 0.85f, k_ink);
        Path p; p.n = 0;                                                                      /* to the stick's name */
        path_line(&p, AT(163), 294, AT(143), 246);
        draw_path(rgba, w, h, &p, 0.6f, k_line);
#undef BOX
#undef AT
    }
    draw_view_icon(rgba, w, h, 699, 279.5f, 4, 0.6f, k_ink);
    draw_menu_icon(rgba, w, h, 1091, 279.5f, 4, 0.6f, k_ink);
    for (int i = 0; i < 2; i++) {                   /* "L Stick", "R Stick" above their sticks */
        const int x0 = i ? 922 : 800, x1 = i ? 990 : 868, to = i ? 1038 : 752;
        for (int y = 483; y < 507; y++)
            for (int x = x0; x < x1; x++) {
                const uint8_t* q = before + 4 * ((size_t)y * w + x);
                const int v = q[0] > q[1] ? q[0] : q[1];
                blend(rgba + 4 * ((size_t)(y - 265) * w + x - (x0 + x1) / 2 + to), k_ink, v > 24 ? v / 255.0f : 0);
            }
    }
    {   /* D-pad */
        Path p; p.n = 0;
        const float x = 675, y = 319, a = 7, b = 22;
        const float q[13][2] = { { -a, -b }, { a, -b }, { a, -a }, { b, -a }, { b, a }, { a, a }, { a, b }, { -a, b },
                                 { -a, a }, { -b, a }, { -b, -a }, { -a, -a }, { -a, -b } };
        for (int i = 0; i < 12; i++) path_line(&p, x + q[i][0], y + q[i][1], x + q[i + 1][0], y + q[i + 1][1]);
        draw_path(rgba, w, h, &p, 0.9f, k_line);
    }
    static const struct { float dx, dy; const char* t; } face[4] = { { 0, 19, "A" }, { 19, 0, "B" }, { -19, 0, "X" }, { 0, -19, "Y" } };
    const float* cols[4] = { green, red, blue, yellow };
    for (int i = 0; i < 4; i++) {
        const float x = 1115 + face[i].dx, y = 319 + face[i].dy;
        draw_rrect(rgba, w, h, x - 10.5f, y - 10.5f, x + 10.5f, y + 10.5f, 10.5f, 0.8f);
        draw_text(rgba, w, h, face[i].t, x, y, 10, 0.95f, cols[i]);
    }
}

/* Key names are the Windows key-cap path's; the glyphs do not use labels. */
void pad_prompt_labels_from_vks(PadPromptLabels* out, const int vks[PAD_PROMPT_BUTTON_COUNT])
{
    (void)vks;
    if (out) memset(out, 0, sizeof(*out));
}
#else
typedef int pad_prompt_glyph_disabled;   /* ISO C: a unit needs one declaration */
#endif

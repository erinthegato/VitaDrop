/*
 * VitaDrop screen drawing.
 *
 * Theme: clean white and sky blue, soft pinstripes, rounded white cards and
 * glossy pill-shaped buttons. Change the colours below to restyle the app.
 */
#include <stdio.h>
#include <string.h>

#include "qrcodegen.h"
#include "ui.h"

#define SCREEN_W 960
#define SCREEN_H 544

/* ---------- colours ---------- */
#define WHITE    RGBA8(255, 255, 255, 255)
#define BLACK    RGBA8(30, 34, 40, 255)
#define STRIPE   RGBA8(234, 242, 247, 255)
#define BORDER   RGBA8(198, 225, 238, 255)
#define SKY      RGBA8(52, 190, 237, 255)    /* main accent */
#define SKY_DARK RGBA8(22, 146, 203, 255)    /* button outline, link text */
#define SKY_LITE RGBA8(132, 219, 247, 255)   /* button shine */
#define PALE     RGBA8(232, 245, 251, 255)   /* address box */
#define TRACK    RGBA8(220, 233, 241, 255)   /* empty progress bar */
#define TEXT     RGBA8(68, 76, 86, 255)
#define DIM      RGBA8(140, 150, 161, 255)
#define GREEN    RGBA8(70, 180, 70, 255)

/* ---------- shapes ---------- */

/* A filled rectangle with rounded corners (colours must be fully opaque). */
static void round_rect(float x, float y, float w, float h, float r, unsigned int c)
{
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    vita2d_draw_rectangle(x + r, y, w - 2 * r, h, c);
    vita2d_draw_rectangle(x, y + r, r, h - 2 * r, c);
    vita2d_draw_rectangle(x + w - r, y + r, r, h - 2 * r, c);
    vita2d_draw_fill_circle(x + r, y + r, r, c);
    vita2d_draw_fill_circle(x + w - r, y + r, r, c);
    vita2d_draw_fill_circle(x + r, y + h - r, r, c);
    vita2d_draw_fill_circle(x + w - r, y + h - r, r, c);
}

/* A white card with a thin sky-blue outline. */
static void card(float x, float y, float w, float h)
{
    round_rect(x, y, w, h, 22, BORDER);
    round_rect(x + 3, y + 3, w - 6, h - 6, 19, WHITE);
}

/* Text size on the buttons. Shrinks a little when a screen has many buttons. */
static float g_pill_scale = 0.85f;

/* A glossy pill-shaped button with a label. */
static void pill_button(vita2d_pgf *font, float x, float y, const char *label)
{
    float tw = vita2d_pgf_text_width(font, g_pill_scale, label);
    float w = tw + 44, h = 36;
    round_rect(x, y, w, h, h / 2, SKY_DARK);
    round_rect(x + 2, y + 2, w - 4, h - 4, (h - 4) / 2, SKY);
    round_rect(x + 10, y + 4, w - 20, 7, 3.5f, SKY_LITE);            /* shine */
    vita2d_pgf_draw_text(font, x + 22, y + 25, WHITE, g_pill_scale, label);
}

static float pill_width(vita2d_pgf *font, const char *label)
{
    return vita2d_pgf_text_width(font, g_pill_scale, label) + 44;
}

static void text_centered(vita2d_pgf *font, float cx, float y, unsigned int c,
                          float scale, const char *text)
{
    float w = vita2d_pgf_text_width(font, scale, text);
    vita2d_pgf_draw_text(font, cx - w / 2, y, c, scale, text);
}

/* Pinstriped background, white title bar on top, and a bottom bar with
 * the given button labels, laid out from the right. */
static void frame_with(vita2d_pgf *font, const char *subtitle, const char **labels, int count)
{
    for (int y = 0; y < SCREEN_H; y += 8)
        vita2d_draw_rectangle(0, y, SCREEN_W, 3, STRIPE);

    /* title bar */
    vita2d_draw_rectangle(0, 0, SCREEN_W, 68, WHITE);
    vita2d_draw_rectangle(0, 68, SCREEN_W, 4, SKY);
    vita2d_draw_rectangle(0, 72, SCREEN_W, 2, BORDER);
    vita2d_pgf_draw_text(font, 36, 46, SKY, 1.6f, "VitaDrop");
    vita2d_pgf_draw_text(font, 36 + vita2d_pgf_text_width(font, 1.6f, "VitaDrop") + 16,
                         44, DIM, 0.9f, subtitle);

    /* bottom bar with buttons, right-aligned; smaller text if they don't fit */
    vita2d_draw_rectangle(0, 490, SCREEN_W, 2, BORDER);
    vita2d_draw_rectangle(0, 492, SCREEN_W, SCREEN_H - 492, WHITE);
    g_pill_scale = 0.85f;
    for (int tries = 0; tries < 6; tries++) {
        float total = 0;
        for (int i = 0; i < count; i++) total += pill_width(font, labels[i]) + 14;
        if (total <= SCREEN_W - 40) break;
        g_pill_scale -= 0.05f;
    }
    float x = SCREEN_W - 30;
    for (int i = 0; i < count; i++) {
        x -= pill_width(font, labels[i]);
        pill_button(font, x, 500, labels[i]);
        x -= 14;
    }
}

static void frame(vita2d_pgf *font, int show_screen_off)
{
    const char *labels[5];
    int n = 0;
    labels[n++] = "START  Exit";
    if (show_screen_off) labels[n++] = "TRIANGLE  Screen off";
    if (show_screen_off) labels[n++] = "SQUARE  VitaShell";
    if (show_screen_off) labels[n++] = "SELECT  GitHub";
    frame_with(font, "File Transfer", labels, n);
}

/* A progress bar, percent 0..100. */
static void progress_bar(float x, float y, float w, int percent)
{
    round_rect(x, y, w, 18, 9, TRACK);
    float fill = w * percent / 100.0f;
    if (fill > 0 && fill < 18) fill = 18;
    if (fill > 0) {
        round_rect(x, y, fill, 18, 9, SKY);
        round_rect(x + 4, y + 2, fill - 8 > 0 ? fill - 8 : 0, 6, 3, SKY_LITE);
    }
}

/* Draws the QR code centred inside a square box. */
static void draw_qr(const uint8_t *qr, int box_x, int box_y, int box)
{
    int modules = qrcodegen_getSize(qr);
    int border = 4;                               /* white margin scanners need */
    int cell = box / (modules + border * 2);
    if (cell < 1) cell = 1;
    int full = cell * (modules + border * 2);
    int x = box_x + (box - full) / 2;
    int y = box_y + (box - full) / 2;

    vita2d_draw_rectangle(x, y, full, full, WHITE);
    for (int row = 0; row < modules; row++)
        for (int col = 0; col < modules; col++)
            if (qrcodegen_getModule(qr, col, row))
                vita2d_draw_rectangle(x + (col + border) * cell, y + (row + border) * cell,
                                      cell, cell, BLACK);
}

static void format_size(uint64_t bytes, char *out, size_t size)
{
    if (bytes >= 1024ULL * 1024 * 1024)
        snprintf(out, size, "%.2f GB", bytes / (1024.0 * 1024 * 1024));
    else if (bytes >= 1024 * 1024)
        snprintf(out, size, "%.1f MB", bytes / (1024.0 * 1024));
    else
        snprintf(out, size, "%.0f KB", bytes / 1024.0);
}

/* ---------- screens ---------- */

void ui_draw_waiting(vita2d_pgf *font)
{
    frame(font, 0);
    card(230, 150, 500, 250);

    /* a little Wi-Fi symbol made of arcs (circles masked by white) */
    float cx = 480, cy = 255;
    vita2d_draw_fill_circle(cx, cy, 46, SKY);
    vita2d_draw_fill_circle(cx, cy, 36, WHITE);
    vita2d_draw_fill_circle(cx, cy, 26, SKY);
    vita2d_draw_fill_circle(cx, cy, 16, WHITE);
    vita2d_draw_fill_circle(cx, cy, 7, SKY);
    vita2d_draw_rectangle(cx - 50, cy, 100, 50, WHITE);           /* keep top half only */

    text_centered(font, 480, 300, TEXT, 1.3f, "Waiting for Wi-Fi...");
    text_centered(font, 480, 335, DIM, 0.9f, "Connect the Vita to the same network as your phone.");
    text_centered(font, 480, 362, DIM, 0.9f, "Settings > Network > Wi-Fi Settings");
}

void ui_draw_main(vita2d_pgf *font, const char *url, const uint8_t *qr, int have_qr,
                  const ServerStatus *st, const char *save_dir,
                  int shortcut_ready)
{
    char line[200], size_text[32];
    frame(font, 1);

    /* left card: QR code */
    card(30, 92, 390, 384);
    if (have_qr) draw_qr(qr, 50, 104, 350);

    /* right card: instructions, address and status */
    float x = 466, w = 440;
    card(440, 92, 490, 384);

    vita2d_pgf_draw_text(font, x, 136, TEXT, 1.3f, "Scan to send files");
    vita2d_pgf_draw_text(font, x, 168, DIM, 0.9f, "Point your iPhone camera at the code,");
    vita2d_pgf_draw_text(font, x, 192, DIM, 0.9f, "or type this address in any browser:");

    round_rect(x, 206, w, 42, 21, BORDER);
    round_rect(x + 2, 208, w - 4, 38, 19, PALE);
    text_centered(font, x + w / 2, 234, SKY_DARK, 1.05f, url);

    vita2d_draw_rectangle(x, 266, w, 2, STRIPE);

    /* counters */
    vita2d_pgf_draw_text(font, x, 294, DIM, 0.8f, "FILES RECEIVED");
    snprintf(line, sizeof(line), "%d", st->files_received);
    vita2d_pgf_draw_text(font, x, 332, TEXT, 1.6f, line);

    vita2d_pgf_draw_text(font, x + 230, 294, DIM, 0.8f, "TOTAL SIZE");
    format_size(st->bytes_received, size_text, sizeof(size_text));
    vita2d_pgf_draw_text(font, x + 230, 332, TEXT, 1.6f, size_text);

    vita2d_draw_rectangle(x, 350, w, 2, STRIPE);

    /* current transfer or last message */
    if (st->busy && st->current_total > 0) {
        int percent = (int)(st->current_done * 100 / st->current_total);
        snprintf(line, sizeof(line), "%.30s", st->current_name);
        vita2d_pgf_draw_text(font, x, 382, TEXT, 0.9f, line);
        snprintf(line, sizeof(line), "%d%%", percent);
        vita2d_pgf_draw_text(font, x + w - vita2d_pgf_text_width(font, 0.9f, line), 382,
                             SKY_DARK, 0.9f, line);

        progress_bar(x, 394, w, percent);
    } else {
        unsigned int color = st->files_received ? GREEN : DIM;
        if (st->files_received)
            vita2d_draw_fill_circle(x + 7, 390, 7, GREEN);
        snprintf(line, sizeof(line), "%.40s", st->message);
        vita2d_pgf_draw_text(font, x + (st->files_received ? 22 : 0), 397, color, 0.9f, line);
    }

    if (shortcut_ready) {
        vita2d_draw_fill_circle(x + 5, 433, 5, SKY);
        vita2d_pgf_draw_text(font, x + 16, 438, DIM, 0.8f, "Share-menu shortcut: vitadrop.local");
    }
    snprintf(line, sizeof(line), "Saved to %s/", save_dir);
    vita2d_pgf_draw_text(font, x, 460, DIM, 0.8f, line);
}

/*
 * Draws text word-wrapped to width w, at most max_lines lines.
 * Returns the y of the line after the last one drawn.
 */
static float wrap_text(vita2d_pgf *font, float x, float y, float w, float line_h,
                       float scale, unsigned int color, const char *text, int max_lines)
{
    char line[200];
    const char *p = text;
    for (int n = 0; *p && n < max_lines; n++) {
        while (*p == ' ') p++;
        size_t fit = 0, i = 0;
        while (p[i] && i < sizeof(line) - 1) {
            size_t j = i;
            while (p[j] && p[j] != ' ' && j < sizeof(line) - 1) j++;
            memcpy(line, p, j);
            line[j] = '\0';
            if (fit && vita2d_pgf_text_width(font, scale, line) > w) break;
            fit = j;
            i = j;
            while (p[i] == ' ') i++;
        }
        if (fit == 0) fit = i;
        memcpy(line, p, fit);
        line[fit] = '\0';
        vita2d_pgf_draw_text(font, x, y, color, scale, line);
        y += line_h;
        p += fit;
    }
    return y;
}

void ui_draw_github(vita2d_pgf *font, const char **repos, int count, int selected,
                    const GithubStatus *gs, int busy, const char *save_dir, int vitashell)
{
    char line[200], a[32], b[32];
    const char *labels[4] = { "START  Exit", busy ? "CIRCLE  Stop" : "CIRCLE  Back",
                              "CROSS  Download", "SQUARE  VitaShell" };
    frame_with(font, "Get from GitHub", labels, busy ? 2 : (vitashell ? 4 : 3));

    /* left card: the repos from github.txt */
    card(30, 92, 390, 384);
    vita2d_pgf_draw_text(font, 56, 136, TEXT, 1.3f, "Pick a game");
    vita2d_pgf_draw_text(font, 56, 164, DIM, 0.8f, "UP / DOWN to choose");
    for (int i = 0; i < count; i++) {
        float y = 182 + i * 34;
        if (i == selected) {
            round_rect(48, y, 354, 30, 15, BORDER);
            round_rect(50, y + 2, 350, 26, 13, PALE);
        }
        snprintf(line, sizeof(line), "%.34s", repos[i]);
        vita2d_pgf_draw_text(font, 66, y + 22, i == selected ? SKY_DARK : TEXT, 0.9f, line);
    }

    /* right card: what's happening */
    float x = 466, w = 440;
    card(440, 92, 490, 384);
    vita2d_pgf_draw_text(font, x, 136, TEXT, 1.3f, "Download the newest .vpk");
    vita2d_pgf_draw_text(font, x, 168, DIM, 0.9f, "Press CROSS to get the newest release");
    vita2d_pgf_draw_text(font, x, 192, DIM, 0.9f, "of the game on the left. No phone needed.");
    vita2d_draw_rectangle(x, 212, w, 2, STRIPE);

    if (gs->state == GH_IDLE) {
        vita2d_pgf_draw_text(font, x, 250, DIM, 0.9f, "The repo must be public on GitHub.");
        vita2d_pgf_draw_text(font, x, 276, DIM, 0.9f, "To change the list, edit github.txt");
        snprintf(line, sizeof(line), "in %s/ and send it back.", save_dir);
        vita2d_pgf_draw_text(font, x, 302, DIM, 0.9f, line);
        return;
    }

    if (gs->release[0]) {
        snprintf(line, sizeof(line), "%.40s  (release %.20s)", gs->file, gs->release);
        vita2d_pgf_draw_text(font, x, 248, TEXT, 0.9f, line);
    } else {
        snprintf(line, sizeof(line), "%.40s", gs->repo);
        vita2d_pgf_draw_text(font, x, 248, TEXT, 0.9f, line);
    }

    if (gs->state == GH_CHECKING || gs->state == GH_DOWNLOADING) {
        int percent = gs->total ? (int)(gs->done * 100 / gs->total) : 0;
        progress_bar(x, 266, w, percent);
        if (gs->total) {
            format_size(gs->done, a, sizeof(a));
            format_size(gs->total, b, sizeof(b));
            snprintf(line, sizeof(line), "%s of %s", a, b);
        } else {
            snprintf(line, sizeof(line), "%.60s", gs->message);
        }
        vita2d_pgf_draw_text(font, x, 312, DIM, 0.9f, line);
        if (gs->total) {
            snprintf(line, sizeof(line), "%d%%", percent);
            vita2d_pgf_draw_text(font, x + w - vita2d_pgf_text_width(font, 0.9f, line), 312,
                                 SKY_DARK, 0.9f, line);
        }
    } else if (gs->state == GH_DONE) {
        vita2d_draw_fill_circle(x + 7, 280, 7, GREEN);
        snprintf(line, sizeof(line), "%.50s", gs->message);
        vita2d_pgf_draw_text(font, x + 22, 287, GREEN, 0.9f, line);
        vita2d_pgf_draw_text(font, x, 330, TEXT, 0.9f, "To install it:");
        vita2d_pgf_draw_text(font, x, 356, DIM, 0.9f, "1. Press SQUARE to open VitaShell.");
        vita2d_pgf_draw_text(font, x, 382, DIM, 0.9f, "2. Go to");
        snprintf(line, sizeof(line), "    %s/", save_dir);
        vita2d_pgf_draw_text(font, x, 408, SKY_DARK, 0.9f, line);
        snprintf(line, sizeof(line), "3. Select %.30s and press X.", gs->file);
        vita2d_pgf_draw_text(font, x, 434, DIM, 0.9f, line);
    } else {
        /* error: the plain message in red, then the exact reason, small */
        float y = wrap_text(font, x, 290, w, 26, 0.9f, RGBA8(210, 70, 60, 255), gs->message, 3);
        if (gs->detail[0])
            wrap_text(font, x, y + 8, w, 20, 0.75f, DIM, gs->detail, 2);
        vita2d_pgf_draw_text(font, x, 440, DIM, 0.9f, "Press CROSS to try again.");
    }
}

/* The songbook melody on the OP-1 (JB_MEL): field 7 of a book line, written by the companion from a Jazzbook lead sheet.
 * Reads out/melody_book.txt and out/melody_expect.txt (written by tests/melody.test.cjs from tests/melody-lead.json) and
 * checks: the notes decode as written; the played copy (swing, pickup, bars) goes to jb_lead.c; the lead plays in the
 * first chorus only (head in), and with a chorus count also in the last; MIX and SETTINGS MELODY; the scrolling staff.
 * Writes out/melody_frames.txt (render_frames.py -> out/melody-preview.png). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int host_lines_n;
#include "../plugins/jazzband/jazzband.c"

static int16_t params[8] = {14894, 24000, 0, 0};
static int fails; static FILE *frames;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } else { printf("ok:   " __VA_ARGS__); printf("\n"); } } while (0)
static void run(int n) { for (int i = 0; i < n; i++) { int16_t l[64] = {0}, r[64] = {0}; FX_jazzband.render_stereo(2, l, r, params); } }
static int wstep, rstep;
static void turn(int d) { wstep = ((wstep + d) % 127 + 127) % 127; params[2] = (int16_t)((wstep * 32768 + 16384) / 127); run(1); }
static void rturn(int d) { rstep = ((rstep + d) % 127 + 127) % 127; params[3] = (int16_t)((rstep * 32768 + 16384) / 127); run(1); }
static void push(void) { params[7] ^= 0x80; run(2); }
static void red(void) { params[7] = (int16_t)(params[7] ^ (int16_t)0x8000); run(1); }
static void bpush(void) { op1_fx_page[2][0] ^= 1; run(2); }
static void tap(void) { host_shift = 1; run(20); host_shift = 0; run(1); }
static jb_t *e;
static void go(int scr) { for (int k = 0; k < SCR_N && e->screen != scr; k++) tap(); }
static void frame(const char *label) {
    host_lines_n = 0; SCREEN_jazzband.update(0, 16);
    fprintf(frames, "F %s\n", label);
    for (int i = 0; i < host_lines_n && i < 4096; i++) { host_line_t *l = &host_line_log[i];
        fprintf(frames, "%d %d %d %d %d %08x\n", l->x0, l->y0, l->x1, l->y1, l->w, l->rgba); }
}
static char book[8192];
static long lead_notes;                                  /* notes jb_lead.c started (counted from its voices) */

int main(void) {
    setvbuf(stdout, 0, _IONBF, 0);
    host_sine_init(); jb_host_op1_tempo = 0;
    op1_beat_t *bc = host_beat(); bc->len = (int32_t)((2646000LL * 16384) / 120); bc->next = 0; bc->step = 0;
    FILE *f = fopen("out/melody_book.txt", "rb"), *x = fopen("out/melody_expect.txt", "rb");
    if (!f || !x) { puts("FAIL: run node tests/melody.test.cjs first (make test-melody does)"); return 1; }
    size_t n = fread(book, 1, sizeof book - 1, f); fclose(f);
    FX_jazzband.init(2); SCREEN_jazzband.init(0); run(2);
    e = &S[2];
    B.bt = book; B.got = (uint32_t)n; B.src = BOOK_USB; B.usb_state = 2; B.ok = 1;
    book_index(); run(2);
    frames = fopen("out/melody_frames.txt", "w");
    CHECK(B.n == 2 && e->song == 0 && e->nbars == 8, "book: 2 songs; the first has 8 bars (the form unrolled)");

    /* decoded as written */
    {   int ok = melw_n > 0, k = 0, a, d, p;
        while (fscanf(x, "%d %d %d", &a, &d, &p) == 3 && k < melw_n) { if (MELW[k].a != a || MELW[k].d != d || MELW[k].p != p) ok = 0; k++; if (fgetc(x) == '\n') break; }
        CHECK(ok && k == melw_n, "song 1: %d notes decode exactly as the companion wrote them", melw_n); }
    CHECK(JL.npick == 2 && JL.pick[0].t == 96 && JL.pick[1].t == 144 && JL.pick[0].p == 65, "pickup: 2 notes on beats 3 and 4 of the count-in");
    CHECK(JL.n == melw_n - 2 && JL.first[1] - JL.first[0] == 3 && JL.notes[0].bar == 0 && JL.notes[0].t == 0, "the rest by bar (bar 1: 3 notes)");
    CHECK(JL.notes[1].t == 96 && JL.notes[2].t == 144, "quarters on beats 3 and 4 stay put in swing");
    {   int k = JL.first[2]; CHECK(JL.notes[k].t == 0 && JL.notes[k + 1].t == 16 && JL.notes[k + 2].t == 32, "an 8th-note triplet is not swung"); }
    {   int k = JL.first[6]; CHECK(JL.notes[k].t == 0 && JL.notes[k + 1].t == 32 && JL.notes[k + 2].t == 48, "two 8ths swing: the second on the triplet (32)"); }
    CHECK(has_melody(), "has a melody");

    /* blue press: NAMES -> NUMBERS -> MELODY */
    bpush(); bpush();
    CHECK(e->cview == CV_MELODY, "blue twice: the MELODY view");
    frame("MELODY stopped");

    /* play: the head in chorus 1, then the lead rests (no chorus count) */
    red();
    { long w = 0; while (e->state != ST_PLAY && w < 6000) { run(1); w++; } }
    { long w = 0; int heard = 0; while (e->bar < 1 && w < 6000) { run(1); w++; if (JL.v[0].on) heard = 1; } CHECK(heard, "the horn plays in chorus 1"); }
    { long w = 0; while (!(e->bar == 2 && e->tick == 7) && w < 6000) { run(1); w++; } }
    frame("MELODY playing, bar 3");
    { long w = 0; while (e->chorus < 2 && w < 40000) { run(1); w++; } }
    { long w = 0; while (e->bar < 1 && w < 8000) { run(1); w++; } }   /* chorus 1's last note has let go */
    { long w = 0; int heard = 0; while (e->bar < 3 && w < 8000) { run(1); w++; if (JL.v[0].on && !JL.v[0].rel) heard = 1; } CHECK(e->chorus == 2 && !heard, "chorus 2: the melody rests (solos)"); }
    red(); red();
    { long w = 0; while (e->state != ST_STOP && w < 40000) { run(1); w++; } }

    /* SETTINGS MELODY: every chorus; vibes; octave */
    go(SCR_SETTINGS); turn(SC_MELODY - e->srow); push();
    CHECK(e->scat == SC_MELODY, "SETTINGS: MELODY");
    turn(1); rturn(1); CHECK(e->lmode == 1 && JL.mask == 0xFFFFFFFFu, "PLAYS: EVERY CHORUS");
    turn(1); rturn(1); CHECK(e->lsound == 1 && JL.sound == 3, "SOUND: VIBES");
    turn(1); rturn(1); CHECK(e->loct == 1 && JL.oct == 1, "OCTAVE: UP");
    frame("SETTINGS melody");
    rturn(-1); turn(-1); rturn(-1); turn(-1); rturn(1);
    CHECK(e->lmode == 0 && e->lsound == 0 && e->loct == 0, "back to head in and out, horn, as written");
    /* a chorus count: head in and out */
    turn(-1); push(); turn(SC_PRACTICE - e->srow); push();
    for (int k = 0; k < 8 && setup_row(e->scat, e->srow) != R_CHORUS; k++) turn(1);
    rturn(3);
    CHECK(e->choruses == 3 && JL.mask == (1u | 4u), "3 choruses: the melody in the first and the last");

    /* MIX: the melody row mutes and sets the level */
    go(SCR_MIX);
    turn(4 - e->mrow);
    CHECK(e->mrow == 4, "MIX: the MELODY row");
    rturn(-4); CHECK(e->lpct == 80 && JL.level == 80 * 260, "red: 80 %%");
    push(); CHECK(JL.level == 0, "white press: melody muted");
    frame("MIX with melody");
    push(); CHECK(JL.level == 80 * 260, "and back");

    /* the waltz (song 2): 3/4, a minor key, ballad swing */
    go(SCR_SONGS); turn(1); push();
    CHECK(e->song == 1 && e->nb == 3 && e->ballad == 1 && melw_n == 4, "song 2: a 3/4 ballad with 4 notes");
    go(SCR_PLAY);
    CHECK(e->cview == CV_MELODY, "the view stays MELODY");
    frame("MELODY waltz");
    CHECK(host_missing_glyphs == 0, "every screen uses only font glyphs (%d missing)", host_missing_glyphs);
    (void)lead_notes;
    fclose(frames);
    puts(fails ? "FAILED" : "all ok");
    return fails != 0;
}

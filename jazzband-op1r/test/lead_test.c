/* Lead test: the OP-1 build of the plugin (no JB_WEB) with the shared melody player (plugins/jazzband/jb_lead.c) on.
 * The built-in Autumn Leaves gets a melody; checks each lead sound for pitch, level, timing against the band's bar
 * lines, the chorus mask, the key, silence when stopped, and the bus (no overflow). Writes out/lead_*.wav. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
int host_lines_n;
#define JB_LEAD 1
#include "../plugins/jazzband/jazzband.c"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } else { printf("ok:   " __VA_ARGS__); printf("\n"); } } while (0)

static int16_t knobs[8];
static op1_beat_t *bc;
static void red_push(void) { knobs[7] = (int16_t)(knobs[7] ^ (int16_t)0x8000); }

#define MAXS (44100 * 20)
static int16_t BL[MAXS], BR[MAXS]; static int8_t BBAR[MAXS / 64 + 1]; static long ns;
static long render(long samples) {                     /* appends to BL / BR from ns; records the bar per block */
    long start = ns;
    for (long k = 0; k < samples / 64 && ns + 64 <= MAXS; k++) {
        int16_t l[64] = {0}, r[64] = {0};
        FX_jazzband.render_stereo(2, l, r, knobs);
        bc->next -= OP1_FX_BLOCK << 14; if (bc->next < 0) bc->next += bc->len;
        BBAR[ns / 64] = (int8_t)(S[2].state == ST_PLAY && S[2].tick >= 1 ? S[2].bar : -1);   /* once its tick 0 played: the
                                                         * bar number moves one tick before its downbeat sounds */
        memcpy(BL + ns, l, sizeof l); memcpy(BR + ns, r, sizeof r); ns += 64;
    }
    return start;
}
static void wav(const char *path, long from, long n) {
    FILE *f = fopen(path, "wb"); if (!f) return;
    uint32_t data = (uint32_t)n * 4, sr = 44100, br = sr * 4, riff = 36 + data, fmt = 16; uint16_t pcm = 1, ch = 2, ba = 4, bits = 16;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmt, 4, 1, f);
    fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f);
    fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    for (long i = from; i < from + n; i++) { int16_t fr[2] = {BL[i], BR[i]}; fwrite(fr, 2, 2, f); }
    fclose(f);
}
static double rms(long from, long n) { double e = 0; for (long i = from; i < from + n; i++) e += (double)BL[i] * BL[i]; return sqrt(e / n) / 32768; }
static double pitch(long from, long n) {               /* autocorrelation, 40 .. 1100 Hz, parabolic peak */
    double best = -1e30, c[1200]; int bl = 0;
    for (int lag = 40; lag < 1100; lag++) {
        double s = 0; for (long i = from; i < from + n - lag; i++) s += (double)BL[i] * BL[i + lag];
        c[lag] = s; if (s > best) { best = s; bl = lag; }
    }
    for (int lag = 40; lag < bl; lag++) if (c[lag] > 0.9 * best) { bl = lag; break; }   /* the first strong peak, not a multiple */
    while (bl + 1 < 1100 && c[bl + 1] > c[bl]) bl++;
    double a = c[bl - 1], b = c[bl], d = c[bl + 1], off = (a - d) / (2 * (a - 2 * b + d));
    return 44100.0 / (bl + off);
}
static long bar_start(int bar, long from) { for (long k = from / 64; k < ns / 64; k++) if (BBAR[k] == bar) return k * 64; return -1; }
static long onset(long from, long to) {               /* the biggest jump of the 32-sample peak envelope */
    long best = -1; double jump = 0; int prev = 1;
    for (long k = from - 32; k < from; k++) if (abs(BL[k]) > prev) prev = abs(BL[k]);
    for (long i = from; i + 32 <= to; i += 32) {
        int pk = 1; for (long k = i; k < i + 32; k++) if (abs(BL[k]) > pk) pk = abs(BL[k]);
        if ((double)pk / prev > jump) { jump = (double)pk / prev; best = i; }
        prev = pk;
    }
    return best;
}

/* the melody: bar 0 a whole A4, bar 1 four quarters C5 D5 E5 F5, bar 2 a whole A4 at the bar line, bar 3 rest */
static jl_note_t MEL[] = {
    {0, 0, 186, 69, 100},
    {1, 0, 44, 72, 90}, {1, 48, 44, 74, 90}, {1, 96, 44, 76, 90}, {1, 144, 44, 77, 90},
    {2, 0, 186, 69, 110},
};

static void stop_and_settle(void) {
    if (S[2].state != ST_STOP) { red_push(); render(64 * 4); if (S[2].state != ST_STOP) { red_push(); render(64 * 4); } }
    render(44100 * 2);
}
static long play_from_top(void) {
    stop_and_settle();
    ns = 0;                                              /* each run from the start of the buffer */
    long t0 = ns;
    red_push(); render(64);
    return t0;
}

int main(void) {
    setvbuf(stdout, 0, _IONBF, 0);
    host_sine_init();
    bc = host_beat();
    bc->len = (int32_t)((2646000LL * 16384) / 120); bc->next = bc->len / 3; bc->step = 0x100000;
    knobs[0] = 14894; knobs[1] = 30000;
    for (int i = 0; i < 4; i++) host_knobs[i] = knobs[i];
    FX_jazzband.init(2);
    jb_t *e = &S[2];
    CHECK(e->nbars == 32, "Autumn Leaves loads (%d bars)", e->nbars);
    jl_set(MEL, (int)(sizeof MEL / sizeof MEL[0]), 0, 0);
    CHECK(JL.first[0] == 0 && JL.first[1] == 1 && JL.first[2] == 5 && JL.first[3] == 6 && JL.first[31] == 6, "notes indexed by bar");

    for (int i = 0; i < 4; i++) host_sw[2][i] = 1;       /* band muted (Shift mixer): the lead alone */
    static const char *NAME[4] = {"horn", "piano", "guitar", "vibes"};
    double lvl[4];
    for (int s = 0; s < 4; s++) {
        jl_sound(s, 26000, 0);
        long t0 = play_from_top();
        render(44100 * 12);                              /* count-in, bars 0..3, more */
        long b0 = bar_start(0, t0), b1 = bar_start(1, t0), b2 = bar_start(2, t0), b3 = bar_start(3, t0);
        CHECK(b0 > 0 && b1 > b0 && b2 > b1 && b3 > b2, "%s: bars 1-4 play (%ld %ld %ld %ld)", NAME[s], b0, b1, b2, b3);
        if (b3 < 0) continue;
        char path[64]; snprintf(path, sizeof path, "out/lead_%s.wav", NAME[s]); wav(path, t0, ns - t0);
        if (s == 1 || s == 2) printf("      (%s: %s)\n", NAME[s], PKS.ok[s == 1 ? 2 : 3] ? "sound pack" : "no pack here: the stand-in synth");
        double f = pitch(b0 + 11025, 8192);
        int want = s == 2 ? 220 : 440;                   /* the guitar pack sounds an octave under written */
        double cents = 1200 * log2(f / want);
        if (s == 2) CHECK(fabs(cents) < 15 || fabs(1200 * log2(f / 440)) < 15, "%s: the A4 in tune (%.1f Hz)", NAME[s], f);
        else CHECK(fabs(cents) < 10, "%s: the A4 in tune (%.1f Hz, %+.1f cents)", NAME[s], f, cents);
        lvl[s] = rms(b0 + 4410, 22050);
        CHECK(lvl[s] > 0.01, "%s: audible (rms %.3f)", NAME[s], lvl[s]);
        /* quarters in bar 1: C5 D5 E5 F5, each starting on its beat */
        long beat = (b2 - b1) / 4;
        static const double Q[4] = {523.25, 587.33, 659.26, 698.46};
        int inq = 1;
        for (int q = 0; q < 4; q++) { double fq = pitch(b1 + q * beat + 2400, 4096); if (s != 2 && fabs(1200 * log2(fq / Q[q])) > 20) inq = 0; }
        if (s != 2) CHECK(inq, "%s: C5 D5 E5 F5 on the beats of bar 2", NAME[s]);
        long on = onset(b2 - 2205, b2 + 4410);
        if (s == 3) CHECK(on >= b2 - 64 && on < b2 + 441, "%s: bar 3's note starts on the bar line (%+.1f ms)", NAME[s], (on - b2) / 44.1);
        double silent = rms(b3 + 44100 / 2, 22050);
        if (s == 0) CHECK(silent < 0.002, "%s: silent in the rest bar (rms %.4f)", NAME[s], silent);
    }
    CHECK(lvl[3] > lvl[0] * 0.5 && lvl[3] < lvl[0] * 2, "vibes and horn at a similar level (%.3f vs %.3f)", lvl[3], lvl[0]);

    /* the key: transposed up 2, the A4 sounds B4 */
    jl_sound(0, 26000, 0);
    knobs[2] = (int16_t)((2 * 32768 + 16384) / 127);      /* white, two clicks up on PLAY: stopped, the key moves at once */
    long t0 = play_from_top(); render(44100 * 5);
    long b0 = bar_start(0, t0);
    double f = b0 > 0 ? pitch(b0 + 11025, 8192) : 0;
    CHECK(fabs(1200 * log2(f / 493.88)) < 10, "the lead follows the key (%.1f Hz, want B4)", f);
    CHECK(e->transpose == 2, "white knob: up 2 (transpose %d)", e->transpose);
    knobs[2] = (int16_t)(16384 / 127); stop_and_settle();
    /* PLAY's chart views: with a melody loaded, a blue press steps NAMES -> NUMBERS -> MELODY -> NAMES */
    {   int v[3];
        for (int k = 0; k < 3; k++) {
            op1_fx_page[2][0] ^= 1; render(128); v[k] = e->cview;
            if (v[k] != CV_NAMES) {                          /* the frames for out/lead-views.png */
                host_lines_n = 0; SCREEN_jazzband.update(0, 16);
                FILE *fr = fopen(k ? "out/lead_frames.txt" : "out/lead_frames.txt", k ? "a" : "w");
                if (fr) { fprintf(fr, "F %s\n", v[k] == CV_MELODY ? "PLAY melody" : "PLAY numbers");
                    for (int i = 0; i < host_lines_n && i < 4096; i++) { host_line_t *l = &host_line_log[i];
                        fprintf(fr, "%d %d %d %d %d %08x\n", l->x0, l->y0, l->x1, l->y1, l->w, l->rgba); }
                    fclose(fr); }
            }
        }
        CHECK(v[0] == CV_NUMBERS && v[1] == CV_MELODY && v[2] == CV_NAMES, "blue press with a melody: numbers, melody, names");
        CHECK(host_missing_glyphs == 0, "the melody view uses only font glyphs (%d missing)", host_missing_glyphs);
    }

    /* the chorus mask: no melody in chorus 1 */
    JL.mask = ~1u;
    t0 = play_from_top(); render(44100 * 5);
    b0 = bar_start(0, t0);
    CHECK(b0 > 0 && rms(b0, 44100) < 0.001, "no melody in a chorus the mask leaves out (rms %.4f)", b0 > 0 ? rms(b0, 44100) : -1);
    JL.mask = 0xFFFFFFFFu;

    /* level 0: nothing */
    jl_sound(0, 0, 0);
    t0 = play_from_top(); render(44100 * 5);
    b0 = bar_start(0, t0);
    CHECK(b0 > 0 && rms(b0, 44100) < 0.001, "level 0 is silent");

    /* with the band: no overflow on the bus, and silence once stopped */
    for (int i = 0; i < 4; i++) host_sw[2][i] = LVL_DEFAULT[i];
    jl_sound(0, 32767, 0);
    t0 = play_from_top(); render(44100 * 10);
    int pk = 0; for (long i = t0; i < ns; i++) { int a = abs(BL[i]) > abs(BR[i]) ? abs(BL[i]) : abs(BR[i]); if (a > pk) pk = a; }
    CHECK(pk > 3000 && pk < 32767, "band and lead at full level: audible, under full scale (peak %d)", pk);
    wav("out/lead_band.wav", t0, ns - t0);
    /* stop in the middle of a held note: the melody lets go within a fraction of a second (against the same stop
     * with the lead silent: the band's own release) */
    for (int i = 0; i < 4; i++) host_sw[2][i] = 1;
    double after[2];
    for (int k = 0; k < 2; k++) {
        jl_sound(0, k ? 26000 : 0, 0);
        t0 = play_from_top(); render(44100 * 2 + 44100 / 2);  /* count-in, half a second into bar 1's whole note */
        red_push(); render(64 * 4); if (e->state != ST_STOP) { red_push(); render(64 * 4); }
        long rs = render(44100 / 2);
        after[k] = rms(rs + 44100 / 4, 44100 / 4);
    }
    CHECK(after[1] < after[0] + 0.0005, "stop releases a held melody note (rms %.4f a quarter second later; band alone %.4f)", after[1], after[0]);
    stop_and_settle(); ns = 0;
    long z = render(44100);
    CHECK(rms(z, 44100) == 0, "silent after stop");
    int anyv = 0; for (int i = 0; i < JL_NV; i++) anyv |= JL.v[i].on;
    CHECK(!anyv, "lead voices released after stop");

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}

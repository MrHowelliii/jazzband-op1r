/* 1.6: the five screens and the Shift tap, blue through the song and its chart views, white key, explicit bar actions, queued key changes, red tempo
 * and transport, SETUP categories with red values, per-song session settings, and the musical form underneath them:
 * section / bar loops with a key cycle, chorus counts, turnarounds, intros, endings (final chord, tag), ° / ø. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int host_lines_n;
#include "../plugins/jazzband/jazzband.c"

static int16_t params[8] = {14894, 24000, 0, 0};       /* blue part way round */
static FILE *frames;
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } else { printf("ok:   " __VA_ARGS__); printf("\n"); } } while (0)
static void frame(const char *label) {
    host_lines_n = 0; SCREEN_jazzband.update(0, 16);
    fprintf(frames, "F %s\n", label);
    for (int i = 0; i < host_lines_n && i < 4096; i++) { host_line_t *l = &host_line_log[i];
        fprintf(frames, "%d %d %d %d %d %08x\n", l->x0, l->y0, l->x1, l->y1, l->w, l->rgba); }
}
static void run(int n) { for (int i = 0; i < n; i++) { int16_t l[64] = {0}, r[64] = {0}; FX_jazzband.render_stereo(2, l, r, params); } }
static int wstep = 0, rstep = 0;
static void turn(int d) { wstep = ((wstep + d) % 127 + 127) % 127; params[2] = (int16_t)((wstep * 32768 + 16384) / 127); run(1); }
static void rturn(int d) { rstep = ((rstep + d) % 127 + 127) % 127; params[3] = (int16_t)((rstep * 32768 + 16384) / 127); run(1); }
static void push(void) { params[7] ^= 0x80; run(2); }
static void red(void) { params[7] = (int16_t)(params[7] ^ (int16_t)0x8000); run(1); }
static void bpush(void) { op1_fx_page[2][0] ^= 1; run(2); }
static void green(void) { op1_fx_page[2][1] ^= 1; run(2); }
static int bpos = -1;                                   /* blue's position (BLUE_NAV_N over its travel) */
static void nav(int d) {                                /* blue turned d positions (at the ends it stops) */
    if (bpos < 0) bpos = op1_fx_list(op1_fx_param_q15(params, 0), BLUE_NAV_N);
    bpos += d; if (bpos < 0) bpos = 0; if (bpos > BLUE_NAV_N - 1) bpos = BLUE_NAV_N - 1;
    params[0] = (int16_t)((bpos * 32767 + (BLUE_NAV_N - 1) / 2) / (BLUE_NAV_N - 1)); run(1);
}
static jb_t *e;
static void shift_hold(int blocks);
static void go(int scr) { for (int k = 0; k < SCR_N && e->screen != scr; k++) shift_hold(70); }   /* Shift taps */
static void play(void) { red(); long w = 0; while ((e->state != ST_PLAY || e->s_state != ST_PLAY) && w < 6000) { run(1); w++; } }
static void next_bar(void) {                            /* to just after the next bar line, its downbeat generated */
    long w = 0; int t = e->tick;
    while (e->state == ST_PLAY && w < 6000) { run(1); w++; if (e->tick < t) break; t = e->tick; }
    while (e->state == ST_PLAY && e->tick == 0 && w < 6000) { run(1); w++; }
}
static void until_stop(long max) { long w = 0; while (e->state != ST_STOP && w < max) { run(1); w++; } }
static int root(int beat) { return cur_chord(e, beat).root; }
static void setup_open(int cat) {                       /* SETUP, the category list, open one */
    if (e->screen != SCR_SETTINGS) go(SCR_SETTINGS);
    if (e->scat >= 0) { while (e->srow != 0) turn(-1); push(); }   /* BACK */
    turn(cat - e->srow); push();
}
static void set_value(int row, int clicks) {            /* white to the row, red turns its value */
    for (int k = 0; k < 20 && setup_row(e->scat, e->srow) != row; k++) turn(1);
    if (clicks) rturn(clicks);
}
static void shift_hold(int blocks) { host_shift = 1; run(blocks); host_shift = 0; run(1); }   /* 1 block = 1.45 ms */
static void band_to(int i) { turn(i - e->brow); }         /* BAND: white to the instrument */
static void pick(int d) {                               /* SONGS: d rows on, white press */
    if (e->screen != SCR_SONGS) go(SCR_SONGS);
    turn(d); push();
}

static const char BOOK[] =
    "SECTIONS;0;0;0;*A C^7 | A-7 | D-7 | G7 |*B E-7 | A7 | D-7 | G7 |*A C^7 | A-7 | D-7 | G7 |;120;100\n"
    "BLUES;5;0;0;*A F7 | Bb7 | F7 | F7 | Bb7 | Bo7 | F7 | F7 | C7 | Bb7 | F7 | F7 |;140\n"
    "MINOR;9;1;1;A-6 | Bh7 E7b9 | A-6 | A-6 |;132\n";

int main(void) {
    setvbuf(stdout, 0, _IONBF, 0);
    host_sine_init(); jb_host_op1_tempo = 0;
    op1_beat_t *bc = host_beat(); bc->len = (int32_t)((2646000LL * 16384) / 90); bc->next = 0; bc->step = 0;
    FX_jazzband.init(2); SCREEN_jazzband.init(0); run(2);
    e = &S[0];
    B.bt = BOOK; B.got = (uint32_t)(sizeof BOOK - 1); B.src = BOOK_USB; B.usb_state = 2; B.ok = 1;
    book_index(); run(2);
    frames = fopen("out/form_frames.txt", "w");
    CHECK(B.n == 3 && e->song == 0 && e->nbars == 12 && e->nsec == 3, "songbook: 3 songs, SECTIONS has 3 sections (%d)", e->nsec);
    CHECK(e->screen == SCR_PLAY && e->bpm == 120 && e->orig_bpm == 100, "PLAY first; practice tempo 120, original 100");
    frame("PLAY stopped");

    /* ---- blue on PLAY: turn = through the song (the bar cursor), press = the chart view; nothing musical changes */
    nav(3);
    CHECK(e->bcur == 3 && e->screen == SCR_PLAY && e->key_off == 0 && e->bm == 0, "blue 3 on: the cursor on bar 4, the key as it was");
    nav(-5);
    CHECK(e->bcur == 10, "blue 5 back: round past bar 1 to bar 11");
    nav(2);
    CHECK(e->bcur == 0, "and on to bar 1");
    CHECK(e->cview == CV_NAMES, "the chart reads in chord names first");
    bpush();
    CHECK(e->cview == CV_NUMBERS && e->screen == SCR_PLAY && e->bcur == 0, "blue press: chord numbers (still PLAY, the cursor stays)");
    frame("PLAY chord numbers");
    CHECK(!strcmp(DEG[pcof(chord_at(e, 2, 0).root - 0)], "II") && !strcmp(DEG[pcof(chord_at(e, 3, 0).root - 0)], "V")
          && !strcmp(DEG[pcof(chord_at(e, 4, 0).root - 0)], "III"), "numerals in C: D-7 = ii, G7 = V, E-7 = iii");
    CHECK(thirdq(chord_at(e, 2, 0).q) == 3 && thirdq(chord_at(e, 3, 0).q) == 4 && thirdq(chord_at(e, 4, 0).q) == 3
          && !strcmp(RQUALS[Q_MIN7], "7") && !strcmp(RQUALS[Q_DOM7], "7"), "small numerals for the minor chords: ii7 V7 iii7");
    bpush();
    CHECK(e->cview == CV_NAMES, "blue press again: names (no melody in this songbook, so no MELODY view)");
    run(20000);
    CHECK(e->screen == SCR_PLAY && e->bcur == 0 && e->cview == CV_NAMES, "no timeouts: 30 s later nothing has moved");
    push();
    CHECK(e->bm && e->bcur == 0, "white press: the bar menu on blue's bar");
    turn(1); push();                                    /* stopped: START HERE / CANCEL */
    CHECK(!e->bm && e->bcur < 0 && e->state == ST_STOP, "CANCEL: menu and cursor gone");
    { int k0 = e->key_off; turn(2); CHECK(e->key_off == k0 + 2 && !e->key_pend, "white on PLAY, stopped: the key +2 at once");
      turn(-2); CHECK(e->key_off == k0, "and back"); }
    CHECK(e->bcur < 0, "white turns do not move the cursor");

    /* ---- SETUP: categories, red turns values, white acts; session-only; no timeout */
    setup_open(SC_PRACTICE);
    CHECK(e->screen == SCR_SETTINGS && e->scat == SC_PRACTICE && e->srow == 0, "SETUP PRACTICE opens on BACK");
    set_value(R_LOOP, 2);
    CHECK(e->loop == 2 && loop_lo(e) == 4 && loop_hi(e) == 7, "LOOP: red 2 clicks = B section, bars 5-8");
    set_value(R_KSTEP, 1);
    CHECK(e->kstep == KS_UP, "KEY CYCLE: up a half step");
    frame("SETUP practice: loop B, key cycle");
    push();                                              /* white press on a value row does nothing */
    CHECK(e->kstep == KS_UP && e->scat == SC_PRACTICE, "white press on a value row: no change, no exit");
    run(20000);
    CHECK(e->screen == SCR_SETTINGS && e->scat == SC_PRACTICE, "SETUP stays open (no 12 s timeout)");
    while (e->srow != 0) turn(-1);
    push();
    CHECK(e->scat < 0 && e->srow == SC_PRACTICE, "BACK: the category list, on PRACTICE");
    frame("SETUP categories");
    go(SCR_PLAY);
    play();
    CHECK(e->bar == 4 && root(0) == 4, "count-in into the loop: bar 5 (E-7)");
    frame("PLAY loop B");
    next_bar(); next_bar(); next_bar(); next_bar();
    CHECK(e->bar == 4 && e->shift == 1 && root(0) == 5 && e->pass == 1, "pass 2 a half step up: F-7");
    for (int i = 0; i < 4 * 11; i++) next_bar();
    CHECK(e->bar == 4 && e->shift == 0 && e->pass == 12, "after 12 passes: back in the written key");

    /* ---- white key while playing: queued for the next bar, KEY CYCLE OFF, cancel by turning back */
    next_bar();
    turn(2);
    CHECK(e->key_pend && e->key_tgt == 2 && e->transpose == 0 && e->kstep == KS_OFF && e->kmsg > 0, "white +2 while playing: queued; KEY CYCLE OFF");
    frame("PLAY key queued, key cycle off");
    turn(-2);
    CHECK(!e->key_pend, "turned back to the key that plays: the change is cancelled");
    turn(3);
    CHECK(e->key_pend && e->key_tgt == 3, "a further turn updates the target (+3)");
    { int b0 = e->bar; next_bar();
      CHECK(e->bar != b0 && !e->key_pend && wrapk(e->key_off + e->shift) == 3, "at the bar line: +3 plays"); }

    /* ---- red: tempo at once, the form goes on */
    { int b0 = e->bar, c0 = e->chorus, p0 = e->pass; rturn(4);
      CHECK(e->bpm == 124 && e->state == ST_PLAY && e->bar == b0 && e->chorus == c0 && e->pass == p0 && TADJ[0] == 124,
            "red 4 clicks: 124 BPM, same bar, no restart"); }
    for (int i = 0; i < 60; i++) rturn(-5);
    CHECK(e->bpm == 40 && e->state == ST_PLAY, "300 clicks down: held at 40 BPM, still playing");
    for (int i = 0; i < 60; i++) rturn(5);
    CHECK(e->bpm == 320, "300 up: held at 320");
    while (e->bpm > 124) rturn(-1);

    /* ---- blue: the bar cursor selects only; actions explicit (white press); jump at a bar line; cancel */
    { int b0 = e->bar; nav(2);
      CHECK(e->bcur == (b0 + 2) % e->nbars && e->jump < 0 && e->bar == b0, "blue turn: the cursor moves, nothing else");
      run(5000);
      CHECK(e->jump < 0, "no automatic jump (5000 blocks later)"); }
    push();
    CHECK(e->bm && bar_actions(e, 0) == 2 && bar_actions(e, 1) == BA_JUMP && bar_actions(e, 2) == BA_CANCEL, "white press: JUMP NEXT BAR / CANCEL");
    frame("PLAY bar menu (playing)");
    turn(1); push();
    CHECK(!e->bm && e->bcur < 0 && e->jump < 0, "CANCEL: menu, cursor and jump gone");
    { nav(3); int target = e->bcur; push(); push();      /* JUMP NEXT BAR (row 0) */
      CHECK(e->jump == target && !e->bm, "JUMP NEXT BAR: queued (bar %d)", target + 1);
      frame("PLAY jump queued");
      next_bar();
      CHECK(e->bar == target && e->jump < 0 && e->bcur < 0, "the band jumps at the bar line"); }

    /* ---- precedence at one bar line: a song beats a jump; a queued key never reaches the new song */
    { nav(1); push(); push();                            /* a jump queued */
      int jumped = e->jump; turn(1);                     /* and a key (+4) */
      CHECK(jumped >= 0 && e->key_pend, "jump and key both queued");
      pick(1);                                           /* SONGS: BLUES queued (the jump goes) */
      CHECK(e->pend == 1 && e->jump < 0 && e->key_pend, "a queued song drops the queued jump");
      frame("SONGS song queued");
      next_bar();
      CHECK(e->song == 1 && !e->key_pend && wrapk(e->key_off + e->shift) == 0 && e->bar == 0, "at the bar line: BLUES in its own key, no stale key or jump");
      go(SCR_PLAY); }

    /* ---- SONGS: CANCEL QUEUE; stopped: browse without loading, press loads without starting */
    pick(1);
    CHECK(e->pend == 2 && row_song(e->view, e->row - 1) == 2, "MINOR queued; the cursor stays on it, CANCEL QUEUE above");
    { while (e->row != 0) turn(-1); push();
      CHECK(e->pend < 0 && e->song == 1, "CANCEL QUEUE: nothing switches"); }
    run(3000); CHECK(e->song == 1, "still BLUES");
    red(); red(); CHECK(e->state == ST_STOP, "red, red: finish requested then stopped");
    turn(1);
    CHECK(e->song == 1 && e->cursor == 2, "stopped: browsing does not load");
    push();
    CHECK(e->song == 2 && e->state == ST_STOP && e->ballad == 1, "white press loads MINOR (not started); feel from the songbook: ballad");
    frame("SONGS loaded, stopped");
    turn(-2); push();
    CHECK(e->song == 0, "SECTIONS loaded again");
    CHECK(e->loop == 2 && e->kstep == KS_OFF && wrapk(e->key_off) == 3 && e->bpm == 124, "SECTIONS keeps its own loop, key and tempo from earlier");
    turn(1); push();
    CHECK(e->song == 1 && !looping(e) && e->key_off == 0 && e->bpm == 140, "BLUES does not inherit them");
    go(SCR_PLAY);

    /* ---- red presses in every state: count-in, intro, playing, finishing */
    red(); { long w = 0; while (e->state != ST_COUNT && w < 4000) { run(1); w++; } }
    CHECK(e->state == ST_COUNT && red_next(e) == 2, "count-in: red would stop");
    red(); CHECK(e->state == ST_STOP, "red in the count-in: stop");
    setup_open(SC_ARRANGE); set_value(R_INTRO, 2); go(SCR_PLAY);
    CHECK(e->intro == IN_TURN, "ARRANGEMENT INTRO: I-VI-II-V");
    red(); { long w = 0; while (e->state != ST_PLAY && w < 4000) { run(1); w++; } } run(2);
    CHECK(e->kind == BK_INTRO && root(0) == 5 && root(2) == 2, "intro (no count-in): F7 D7");
    frame("PLAY intro");
    red(); CHECK(e->state == ST_STOP, "red in the intro: stop");
    setup_open(SC_ARRANGE); set_value(R_INTRO, 1); set_value(R_TURN, 1);
    setup_open(SC_PRACTICE); set_value(R_CHORUS, 2); go(SCR_PLAY);
    CHECK(e->intro == IN_COUNT && e->turn == TA_IIV && e->choruses == 2, "count-in, II-V turnaround, 2 choruses");
    play();
    CHECK(red_next(e) == 1, "playing: red would finish");
    while (e->bar != 11 && e->state == ST_PLAY) next_bar();
    CHECK(e->chorus == 1 && root(0) == 7 && cur_chord(e, 0).q == Q_MIN7 && root(2) == 0, "chorus 1, bar 12: the turnaround G-7 C7");
    next_bar();
    red();
    CHECK(e->ending == 1 && red_next(e) == 2, "red: finish this pass (then red would stop)");
    frame("PLAY finishing");
    { int fin = 0; long w = 0; while (e->state == ST_PLAY && w < 30000) { run(1); w++; if (e->kind == BK_FINAL) fin = 1; }
      CHECK(fin && e->state == ST_STOP && e->chorus == 2, "the chorus ends on the final chord, then it stops"); }
    setup_open(SC_ARRANGE); set_value(R_END, 1); setup_open(SC_PRACTICE); set_value(R_CHORUS, -1); go(SCR_PLAY);
    play();
    while (e->kind == BK_CHART && e->state == ST_PLAY) next_bar();
    CHECK(e->kind == BK_TAG && root(0) == 7 && cur_chord(e, 0).q == Q_MIN7, "1 chorus, TAG ending: G-7 C7 into F7");
    frame("PLAY tag");
    red();
    CHECK(e->state == ST_STOP, "red while finishing: stop now");

    /* ---- stopped: START HERE; the destination is kept for red */
    nav(4); push();
    CHECK(e->bm && bar_actions(e, 1) == BA_START, "stopped: START HERE / CANCEL");
    frame("PLAY bar menu (stopped)");
    { int target = e->bcur; push();
      long w = 0; while (e->state != ST_PLAY && w < 6000) { run(1); w++; }
      CHECK(e->bar == target && e->sbar == target, "START HERE: count-in, then bar %d", target + 1); }
    red(); red();

    /* ---- stopped key: at once; mute on every screen */
    { int a0 = wrapk(e->key_off + e->shift), d = 1;
      turn(d);
      CHECK(!e->key_pend && wrapk(e->key_off + e->shift) == wrapk(a0 + d), "stopped: the key changes at once (%+d)", d); }
    for (int s = 0; s < SCR_N; s++) { go(s); green(); int m = e->s_muted; green(); CHECK(m && !e->s_muted && e->screen == s, "green mutes and unmutes on screen %d", s); }

    /* ---- BAND (1.5): one row per instrument, players only (samples; a synth only stands in for a missing pack) */
    go(SCR_BAND);
    CHECK(e->screen == SCR_BAND && e->brow == 0, "BAND: its own screen, on DRUMS");
    { band_to(I_PIANO); rturn(1);
      CHECK(e->sty[I_PIANO] == 1, "PIANO +1: RED GARLAND");
      rturn(9);
      CHECK(e->sty[I_PIANO] == NPLAY[I_PIANO] - 1, "PIANO: 10 players, the list stops at the last (no wrap)");
      rturn(3); CHECK(e->sty[I_PIANO] == NPLAY[I_PIANO] - 1, "PIANO: more clicks stay on the last");
      rturn(-12); CHECK(e->sty[I_PIANO] == 0, "PIANO: back down, it stops at BILL EVANS");
      band_to(I_DRUMS); rturn(-2);
      CHECK(e->sty[I_DRUMS] == DR_COBB, "DRUMS -2 from JIMMY COBB: still JIMMY COBB");
      rturn(DR_ROACH);
      CHECK(e->sty[I_DRUMS] == DR_ROACH, "DRUMS: up to MAX ROACH (12 drummers)");
      frame("BAND roach");
      band_to(I_GUITAR); rturn(GT_GILBERTO + 2);
      CHECK(e->sty[I_GUITAR] == GT_GILBERTO, "GUITAR: the list stops at JOAO GILBERTO");
      frame("BAND");
      band_to(I_DRUMS); rturn(-DR_ROACH); band_to(I_GUITAR); rturn(-GT_GILBERTO); }
    setup_open(SC_ARRANGE);
    { int b0 = e->ballad, s0 = e->bossa;
      set_value(R_FEEL, 0); while (e->ballad || e->bossa) rturn(1);
      rturn(1); CHECK(e->ballad && !e->bossa, "FEEL: SWING -> BALLAD");
      rturn(1); CHECK(!e->ballad && e->bossa, "FEEL: BALLAD -> BOSSA NOVA"); frame("SETUP feel bossa");
      rturn(1); CHECK(!e->ballad && !e->bossa, "FEEL: BOSSA NOVA -> SWING");
      while (e->ballad != b0 || e->bossa != s0) rturn(1); }
    setup_open(SC_SONG);
    set_value(R_RTEMPO, 0); push();
    CHECK(e->bpm == 140 && TADJ[1] == 0, "SONG RESET TEMPO: 140");
    set_value(R_RKEY, 0); frame("SETUP song"); push();
    CHECK(e->key_off == 0, "SONG RESET KEY: the written key");
    go(SCR_PLAY);

    /* ---- 1.6: a Shift tap steps through the screens; held, Shift is the mixer */
    { static const int ORDER[SCR_N + 1] = {SCR_PLAY, SCR_MIX, SCR_BAND, SCR_SONGS, SCR_SETTINGS, SCR_PLAY};
      int ok = e->screen == SCR_PLAY;
      for (int k = 1; k <= SCR_N; k++) { shift_hold(70); ok &= e->screen == ORDER[k]; }
      CHECK(ok, "Shift taps: PLAY, MIX, BAND, SONGS, SETTINGS, PLAY");
      host_shift = 1; run(150); int early = e->s_mixshow; run(50); int later = e->s_mixshow;
      frame("Shift held: the mixer overlay");
      host_shift = 0; run(1);
      CHECK(!early && later && e->screen == SCR_PLAY, "held: no overlay for a quarter second (a tap does not flash it), then the mixer, and no tap on release");
      shift_hold(180);
      CHECK(e->screen == SCR_PLAY && !e->s_mixshow, "held 0.26 s: not a tap, the screen stays");
      host_shift = 1; run(10); host_sw[2][0] = (int16_t)(host_sw[2][0] + 300); run(10);
      CHECK(e->s_mixshow, "Shift + turn: the mixer shows at once");
      host_shift = 0; run(1);
      CHECK(e->screen == SCR_PLAY, "Shift + turn, released quickly: a level change, not a tap");
      host_sw[2][0] = (int16_t)(host_sw[2][0] - 300); run(1);
      { int v0 = e->cview; bpush(); CHECK(e->cview != v0, "blue press changes the view"); shift_hold(70);
        CHECK(e->screen == SCR_MIX && !e->bm, "a tap after a view change: MIX"); bpush();
        CHECK(e->cview != v0, "blue press off PLAY: the view stays"); go(SCR_PLAY); bpush();
        CHECK(e->cview == v0, "back on PLAY: names again"); }
      push();
      CHECK(e->bm, "bar menu open");
      shift_hold(70);
      CHECK(!e->bm && e->screen == SCR_MIX, "a tap with the bar menu open: closes it, MIX");
      go(SCR_PLAY);
      play(); next_bar(); int b0 = e->bar;
      for (int k = 0; k < SCR_N; k++) shift_hold(70);
      CHECK(e->state == ST_PLAY && e->screen == SCR_PLAY && e->bar >= b0, "a full round of taps while playing: the band plays on");
      /* MIX: white picks a part, its press mutes it (the level stays for unmuting) */
      shift_hold(70);
      CHECK(e->screen == SCR_MIX && e->mrow == 0, "MIX, on DRUMS");
      turn(1); push();
      CHECK(e->imute == 2 && e->lvl[I_BASS] == 0 && e->lvl[I_DRUMS] > 0, "white to BASS, press: the bass is muted, the drums play");
      frame("MIX bass muted");
      push();
      CHECK(e->imute == 0 && e->lvl[I_BASS] > 0, "press again: the bass is back at its level");
      { int32_t l0 = e->lvl[I_BASS], p0 = (l0 * 100 + 16384) >> 15; rturn(-4); run(1); int p1 = (e->lvl[I_BASS] * 100 + 16384) >> 15;
        CHECK(p1 == p0 - 20 && e->lvl[I_DRUMS] > 0, "red 4 clicks down on BASS: its level %d %% -> %d %%", (int)p0, p1);
        rturn(4); run(1); CHECK(e->lvl[I_BASS] == l0, "and back up: as Shift set it"); }
      shift_hold(70);
      CHECK(e->screen == SCR_BAND, "tap: BAND");
      frame("BAND (tapped to)");
      red(); until_stop(3000); if (e->state != ST_STOP) { red(); until_stop(3000); }
      go(SCR_PLAY); }

    /* drawn symbols: diminished and half-diminished */
    CHECK(QUALS[Q_DIM7][0] == '@' && QUALS[Q_HALFDIM][0] == '&', "dim7 and half-dim use the drawn symbols");
    CHECK(host_missing_glyphs == 0, "every screen uses only font glyphs (%d missing)", host_missing_glyphs);
    fclose(frames);
    puts(fails ? "FAILED" : "all ok");
    return fails != 0;
}

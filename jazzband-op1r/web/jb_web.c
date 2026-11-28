/* jb_web.c - the Jazz Band plugin (plugins/jazzband/jazzband.c, unchanged code) built for the browser as WebAssembly,
 * plus a lead line: the melody of a lead sheet played on the band's own ticks, so lead and band never drift.
 *
 * Build (no libc, no Emscripten):  sh web/build.sh  ->  web/jazzband.wasm
 *
 * The page (an AudioWorklet) calls jbw_render() for 128 frames at a time at 44.1 kHz and reads two float buffers.
 * Songs come in as bars of per-beat chords (jbw_load) and a melody (jbw_lead_*). The OP-1 screen and knobs are not
 * used: the page sets the engine's fields (tempo, feel, players, loops, choruses...) directly. */
#define JB_WEB 1
#include <stdint.h>
#ifndef __wasm__
#include <string.h>                                      /* a native build (the iOS app) has libc */
#endif
#define JB_MAXBARS 512
#define JB_TICK_HOOK(e, bpt) web_tick((void *)(e), (bpt))
#define JB_TRIGGER_HOOK(e, ev, bpt) web_trigger((void *)(e), (const void *)(ev), (bpt))
static void web_tick(void *ev, int bpt_q8);
static void web_trigger(void *e, const void *ev, int bpt_q8);
#define JB_GEN_HOOK(e) web_gen((void *)(e))
#define JB_VOICE_HOOK(e, v) web_voice((void *)(e), (void *)(v))
static void web_voice(void *e, void *v);
static int web_gen(void *e);
#define JB_LEAD 1                                        /* the shared melody (plugins/jazzband/jb_lead.c) */
#define JL_NOTE_HOOK(e, note, vel, wait, len, bpt, dur) web_lead_note((void *)(e), note, vel, wait, len, bpt, dur)
#define JL_WANT_NOTES ((midi_route >> 4) & 1)
static int web_lead_note(void *e, int note, int vel, int wait, int len_samples, int bpt_q8, int dur_ticks);
static unsigned midi_route;                              /* bit i: instrument i (0 drums .. 3 guitar, 4 melody) to MIDI */
#if __has_include("trumpet-data.h")                      /* the play-along's muted trumpet (its build writes the header) */
#define JB_TRUMPET 1
#define JL_RENDER_HOOK(e, L, R) web_lead_render((void *)(e), L, R)
static int web_lead_render(void *e, int32_t *L, int32_t *R);
static void trumpet_on(int note, int vel, int wait, int len_samples);
#endif
#include "../plugins/jazzband/jazzband.c"

int host_lines_n;
#ifdef __wasm__
#define EXPORT(name) __attribute__((export_name(#name)))
#else                                                    /* a native build (the iOS app): ordinary C functions */
#define EXPORT(name)
#endif

/* ------------------------------------------------------------------ memory for the sound packs (bump allocator) */
static uint8_t ARENA[44u << 20] __attribute__((aligned(16)));
static uint32_t arena_used;
EXPORT(jbw_alloc) uint8_t *jbw_alloc(uint32_t n) {
    n = (n + 15) & ~15u;
    if (arena_used + n > sizeof ARENA) return 0;
    uint8_t *p = ARENA + arena_used; arena_used += n; return p;
}
/* a pack the page copied into memory from jbw_alloc: register it like an installed op1r plugin, then rescan */
EXPORT(jbw_add_pack) int jbw_add_pack(const uint8_t *p) {
    if (op1_fx_count < 1) op1_fx_count = 1;
    if (op1_fx_count >= 64) return 0;
    op1_fxs[op1_fx_count++] = (const op1_fx_t *)p;
    for (int i = 0; i < PK_N; i++) { PKS.found[i] = 0; PKS.ok[i] = 0; }
    PKS.state = 0; PKS.cur = -1;
    return 1;
}
#ifndef __wasm__
/* a native build: a .jbp file is laid out for a 32-bit target (op1_fx_t is 16 bytes there, with its 4-byte function
 * pointers). Rebuild the header in this machine's layout in the arena, the audio right after it, and register that. */
int jbw_add_pack_file(const uint8_t *f, uint32_t n) {
    enum { F_PRESS = 8, F_MAGIC = 16, F_CREDIT = 48, F_ZONES = 144 };
    if (n < F_ZONES) return 0;
    jbpack_t *h = (jbpack_t *)jbw_alloc(sizeof(jbpack_t));
    if (!h) return 0;
    const uint32_t *w = (const uint32_t *)(f + F_MAGIC);   /* magic[2], inst, nzones, data_off, data_len, sum, version */
    uint32_t file_data_off = w[4], data_len = w[5];
    if (file_data_off > n || data_len > n - file_data_off) return 0;
    uint8_t *data = jbw_alloc(data_len);
    if (!data) return 0;
    memset(h, 0, sizeof *h);
    memcpy(h->fx.press, f + F_PRESS, 4);
    h->magic[0] = w[0]; h->magic[1] = w[1]; h->inst = w[2]; h->nzones = w[3]; h->data_len = data_len; h->sum = w[6]; h->version = w[7];
    memcpy(h->credit, f + F_CREDIT, 96);
    memcpy(h->zone, f + F_ZONES, sizeof h->zone);
    memcpy(data, f + file_data_off, data_len);
    h->data_off = (uint32_t)(data - (uint8_t *)h);
    return jbw_add_pack((const uint8_t *)h);
}
#endif
EXPORT(jbw_pack_ok) int jbw_pack_ok(int inst) { return inst >= 0 && inst < PK_N && PKS.ok[inst] != 0; }

/* ------------------------------------------------------------------ engine */
#define POS 2                                             /* the master FX position */
static int16_t knobs[8] = {14894, 30000, 0, 0, 0, 0, 0, 0};
static float OUTL[128], OUTR[128];
EXPORT(jbw_out_l) float *jbw_out_l(void) { return OUTL; }
EXPORT(jbw_out_r) float *jbw_out_r(void) { return OUTR; }
static jb_t *E(void) { return &S[POS]; }

EXPORT(jbw_init) void jbw_init(void) {
    host_sine_init();
    if (op1_fx_count < 1) op1_fx_count = 1;
    FX_jazzband.init(POS);
    for (int i = 0; i < 4; i++) host_sw[POS][i] = LVL_DEFAULT[i];
}

/* bars: 9 bytes each, written by the page at jbw_bars(): 4 x (root 0..11, quality Q_*), then a section letter or 0 */
static uint8_t BARBUF[JB_MAXBARS * 9];
EXPORT(jbw_bars) uint8_t *jbw_bars(void) { return BARBUF; }
void jbw_feel(int feel);
EXPORT(jbw_load) void jbw_load(int nbars, int beats, int bpm, int feel) {
    jb_t *e = E();
    if (e->state != ST_STOP) stop(e);
    if (nbars < 1) nbars = 1;
    if (nbars > JB_MAXBARS) nbars = JB_MAXBARS;
    e->nbars = nbars; e->nb = beats == 3 ? 3 : 4; e->tpbar = e->nb * JB_TPB;
    for (int b = 0; b < nbars; b++) {
        const uint8_t *s = BARBUF + 9 * b;
        for (int k = 0; k < 4; k++) {          /* root | colours low nibble << 4, quality | colours high nibble << 4 */
            e->bars[b].beat[k].root = (int8_t)((s[2 * k] & 15) % 12); e->bars[b].beat[k].q = (s[2 * k + 1] & 15) % 9;
            e->bars[b].beat[k].x = (uint8_t)((s[2 * k] >> 4) | (s[2 * k + 1] & 0xF0));
        }
        e->bars[b].section = (char)s[8];
    }
    e->song = 200; e->loaded = 0; e->book_gen = B.gen;          /* not a songbook song: nothing is saved per song */
    set_bpm(e, bpm < 40 ? 40 : bpm > 320 ? 320 : bpm);
    e->orig_bpm = e->bpm;
    e->nsec = 0;
    for (int b = 0; b < e->nbars && e->nsec < 16; b++)
        if (e->bars[b].section) { e->sec_at[e->nsec] = (uint8_t)b; e->sec_ch[e->nsec] = e->bars[b].section; e->nsec++; }
    e->loop = 0; e->lfrom = 0; e->lto = e->nbars - 1; e->kstep = KS_OFF; e->choruses = 0; e->intro = IN_COUNT;
    e->turn = TA_OFF; e->endtype = 0;
    jbw_feel(feel);
    e->shift = 0; e->pass = 0; e->chorus = 1; e->ending = 0; e->tag_i = 0; e->kind = BK_CHART;
    e->bcur = -1; e->sbar = -1; e->jump = -1; e->key_pend = 0; e->bm = 0;
    e->bar = 0; e->tick = 0;
    form_reset(e);
}
EXPORT(jbw_play) void jbw_play(int from_bar) {
    jb_t *e = E();
    e->sbar = from_bar >= 0 && from_bar < e->nbars ? from_bar : -1;
    if (e->state == ST_STOP) start(e);
}
EXPORT(jbw_stop) void jbw_stop(void) { jb_t *e = E(); if (e->state != ST_STOP) stop(e); }
EXPORT(jbw_finish) void jbw_finish(void) {              /* the musical ending after this chorus */
    jb_t *e = E();
    if (e->state == ST_PLAY && e->kind == BK_CHART && !e->ending) { e->ending = 1; plan_next(e); }
    else if (e->state != ST_STOP) stop(e);
}
EXPORT(jbw_tempo) void jbw_tempo(int bpm) { set_bpm(E(), bpm < 40 ? 40 : bpm > 320 ? 320 : bpm); }
/* feel: 0 swing, 1 ballad, 2 bossa nova (the engine's own); web only: 3 two-feel, 4 two-feel for the first chorus then
 * walking, 5 shuffle, 6 samba, 7 even eighths (see web_gen) */
static int xfeel, trade;                                 /* trade: 0 off, else trade this many bars with the drums */
EXPORT(jbw_feel) void jbw_feel(int feel) { jb_t *e = E(); e->ballad = feel == 1; e->bossa = feel == 2; xfeel = feel >= 3 && feel <= 7 ? feel : 0; }
EXPORT(jbw_trade) void jbw_trade(int bars) { trade = bars == 4 || bars == 8 ? bars : 0; }
EXPORT(jbw_transpose) void jbw_transpose(int semis) {
    jb_t *e = E(); semis = wrapk(semis);
    e->key_off = semis; e->transpose = e->s_transpose = semis; e->key_pend = 0;
    if (e->state == ST_PLAY) plan_next(e);
}
/* players: drums 0..11, bass 0..9, piano 0..9, guitar 0..9 (the SETUP BAND rows) */
EXPORT(jbw_player) void jbw_player(int inst, int who) {
    jb_t *e = E();
    if (inst < 0 || inst > 3) return;
    e->band_init = 1;
    e->sty[inst] = (uint8_t)(who < 0 ? 0 : who % NPLAY[inst]);
}
EXPORT(jbw_nplayers) int jbw_nplayers(int inst) { return inst >= 0 && inst < 4 ? NPLAY[inst] : 0; }
/* levels 0..32767 per instrument (0 mutes it) */
EXPORT(jbw_level) void jbw_level(int inst, int q15) {
    if (inst < 0 || inst > 3) return;
    host_sw[POS][inst] = (int16_t)(q15 < 1 ? 1 : q15 > 32767 ? 32767 : q15);   /* never all zero: that means defaults */
}
/* form: choruses (0 = until finish), ending (0 final chord, 1 tag), intro (0 count, 1 last 4 bars, 2 turnaround),
 * turnaround (0 off, 1 II-V, 2 III-VI-II-V), loop: from..to bars (both -1 = off), key step per pass */
EXPORT(jbw_form) void jbw_form(int choruses, int ending, int intro, int turn) {
    jb_t *e = E();
    e->choruses = choruses < 0 ? 0 : choruses; e->endtype = ending & 1; e->intro = intro % IN_N; e->turn = turn % TA_N;
    if (e->state == ST_PLAY) plan_next(e);
}
EXPORT(jbw_loop) void jbw_loop(int from, int to, int kstep) {
    jb_t *e = E();
    if (from < 0 || to < from || to >= e->nbars) { e->loop = 0; }
    else { e->loop = e->nsec + 1; e->lfrom = from; e->lto = to; }   /* loop = nsec + 1: the bar range */
    e->kstep = kstep % KS_N;
    if (e->state == ST_PLAY) plan_next(e);
}
/* where the band is: state | kind << 4 | beat << 8 | chorus << 16; bar separately */
EXPORT(jbw_state) int jbw_state(void) { jb_t *e = E(); return e->state | e->kind << 4 | (e->s_beat & 15) << 8 | (e->chorus & 255) << 16; }
EXPORT(jbw_bar) int jbw_bar(void) { return E()->bar; }
EXPORT(jbw_tick) int jbw_tick(void) { return E()->tick; }
EXPORT(jbw_shift) int jbw_shift(void) { return E()->shift; }

/* ------------------------------------------------------------------ the lead line (jb_lead.c plays it) */
typedef jl_note_t lnote_t;                              /* t, d: 48ths of a quarter note from the bar start */
#define LEAD_MAX 12000
static lnote_t LN[LEAD_MAX];
static lnote_t PICK[32];                                /* the pickup: t from the start of the count-in bar */
static int human = 60;                                  /* 0 = exactly on the grid .. 100 = loose */
static uint32_t hrng = 0x1234567u;
static int hrand(int n) { hrng = hrng * 1664525u + 1013904223u; return n > 0 ? (int)((hrng >> 10) % (uint32_t)n) : 0; }
static int htri(int n) { return hrand(n + 1) + hrand(n + 1) - n; }      /* -n..n, mostly near 0 */
EXPORT(jbw_human) void jbw_human(int amount) { human = amount < 0 ? 0 : amount > 100 ? 100 : amount; }
EXPORT(jbw_lead_buf) lnote_t *jbw_lead_buf(void) { return LN; }
EXPORT(jbw_pick_buf) lnote_t *jbw_pick_buf(void) { return PICK; }
EXPORT(jbw_lead_max) int jbw_lead_max(void) { return LEAD_MAX; }
/* notes written at jbw_lead_buf, sorted by bar then t */
EXPORT(jbw_lead_set) void jbw_lead_set(int n, int npick) {
    jl_set(LN, n < 0 ? 0 : n > LEAD_MAX ? LEAD_MAX : n, PICK, npick < 0 ? 0 : npick > 32 ? 32 : npick);
}
EXPORT(jbw_lead_mask) void jbw_lead_mask(uint32_t m) { JL.mask = m; }
/* sounds: 0 horn, 1 piano pack, 2 guitar (the melody guitar pack when loaded), 3 vibes, 5 bass pack (jb_lead.c);
 * 4 the muted trumpet (when the build has trumpet-data.h), 6 the lead pack (sax) */
#ifdef JB_TRUMPET
#define LEAD_FALLBACK 4
#else
#define LEAD_FALLBACK 0
#endif
EXPORT(jbw_lead_sound) void jbw_lead_sound(int s, int level, int oct) { jl_sound(s >= 0 && s <= 6 ? s : LEAD_FALLBACK, level, oct); }

/* MIDI out: the parts the page sends to another instrument (an OP-1, a synth) as note events, timed from the start
 * of the current render call; the page reads them after each call (jbw_midi_*) and turns them into MIDI. */
typedef struct { uint8_t inst, note, vel, kind; int32_t delay, len; } mev_t;   /* kind 0 note, 1 clock (24 ppq) */
#define MQ_MAX 128
static mev_t MQ[MQ_MAX]; static int mq_n, mq_base;
static int midi_clock;
EXPORT(jbw_midi_route) void jbw_midi_route(int mask, int clock) { midi_route = (unsigned)mask; midi_clock = clock; }
EXPORT(jbw_midi_buf) mev_t *jbw_midi_buf(void) { return MQ; }
EXPORT(jbw_midi_n) int jbw_midi_n(void) { return mq_n; }
static void mq_push(int inst, int note, int vel, int delay, int len, int kind) {
    if (mq_n >= MQ_MAX) return;
    mev_t *m = &MQ[mq_n++];
    m->inst = (uint8_t)inst; m->note = (uint8_t)(note < 0 ? 0 : note > 127 ? 127 : note); m->vel = (uint8_t)(vel < 1 ? 1 : vel > 127 ? 127 : vel);
    m->kind = (uint8_t)kind; m->delay = mq_base + (delay < 0 ? 0 : delay); m->len = len;
}
static void midi_band_note(jb_t *e, const ev_t *ev, int delay) {
    if (!((midi_route >> ev->inst) & 1) || e != &S[POS]) return;
    static const uint8_t GM[D_N] = {36, 38, 51, 42, 49, 37, 48, 45, 70, 63};   /* kick snare ride hat crash stick toms shaker conga */
    int note = ev->inst == I_DRUMS ? (ev->note < D_N ? GM[ev->note] : 37) : ev->note;
    mq_push(ev->inst, note, ev->vel, delay, (int)((int64_t)ev->dur * (e->spt >> 14)), 0);
}

/* A player's touch for the band. Each instrument sits in its own place around the beat (the ride and the bass on
 * top of it, the piano and the guitar a little behind), moves a few milliseconds from note to note, and never hits
 * two notes equally hard. A voice can only start later than its tick, so "ahead" means "delayed the least". */
static void web_trigger(void *e_, const void *ev_, int bpt_q8) {
    jb_t *e = (jb_t *)e_; const ev_t *ev = (const ev_t *)ev_;
    if (!human) { midi_band_note(e, ev, 0); trigger(e, ev, bpt_q8); return; }
    static const int16_t BASE[4] = {0, 110, 380, 230}, VAR[4] = {70, 170, 330, 170}, VELJ[4] = {7, 6, 8, 6};   /* samples at 44.1 kHz */
    static int last_tick = -1, last_bar = -1, off[4];
    if (e->tick != last_tick || e->bar != last_bar) {       /* one placement per instrument per tick: chords stay together */
        last_tick = e->tick; last_bar = e->bar;
        for (int i = 0; i < 4; i++) off[i] = (BASE[i] + hrand(VAR[i])) * human / 60;
    }
    ev_t x = *ev;
    int inst = x.inst > 3 ? 3 : x.inst;
    int v = x.vel + htri(VELJ[inst]) * human / 60;
    x.vel = (uint8_t)(v < 12 ? 12 : v > 127 ? 127 : v);
    uint8_t a0[JB_VOICES]; int32_t g0[JB_VOICES]; const uint8_t *d0[JB_VOICES];
    for (int i = 0; i < JB_VOICES; i++) { a0[i] = e->v[i].active; g0[i] = e->v[i].g; d0[i] = e->v[i].pk_d; }
    trigger(e, &x, bpt_q8);
    int d = off[inst];
    if (inst == I_DRUMS) d = x.note == D_RIDE ? 0 : hrand(60) * human / 60;        /* the ride leads the band */
    if (inst == I_PIANO) d += hrand(90) * human / 60;                              /* fingers do not land as one */
    midi_band_note(e, &x, d);
    for (int i = 0; i < JB_VOICES; i++) {
        voice_t *vv = &e->v[i];
        if (vv->active && (!a0[i] || vv->g != g0[i] || vv->pk_d != d0[i])) vv->wait += d;
    }
}

/* the web build's recorded lead voices, against jb_lead.c's horn (web/test) */
#ifndef GLEAD_PK_G
#define GLEAD_PK_G 1400                                 /* the melody guitar against the synth lead (web/test) */
#endif
#ifndef LEAD_PK_G
#define LEAD_PK_G 1600                                  /* a sustained note sits a little under the synth lead (web/test) */
#endif
static float fsin(float ph) {                             /* ph in turns */
    ph -= (float)(int)ph; if (ph < 0) ph += 1;
    float x = ph * 8192.0f; int i = (int)x; float fr = x - i;
    return (host_sine[i & 8191] + (host_sine[(i + 1) & 8191] - host_sine[i & 8191]) * fr) * (1.0f / 32767.0f);
}
/* ---- the melody guitar's expression. A sampler playing a lead sheet picks every note the same way and holds it
 * dead still; a guitarist slides into some notes, hammers on and pulls off between close ones, and bends held notes
 * with finger vibrato (on a guitar the pitch only goes up). Per voice: the pitch in cents around the note, applied
 * to the sample step once a block (web_voice, called from render_voice). */
static uint32_t lead_clock;                              /* samples rendered (jbw_render) */
typedef struct {
    const uint8_t *d; const jbzone_t *z; int note;       /* the voice this belongs to (its zone data), the note */
    float slide, slide_k;                                /* cents below the note, and how fast it closes (per block) */
    float vib, vib_rate, vib_max, vib_ph; int age, vib_at, vib_ramp;   /* vibrato depth now, its target, timing in blocks */
    int pend_wait, pend_note, pend_len;                  /* a hammer-on / pull-off to come, samples from now */
} gx_t;
static gx_t GX[JB_VOICES];
static uint32_t gx_inc(const jbzone_t *z, int note) {
    int d = note - z->key; if (d < -48) d = -48; if (d > 48) d = 48;
    return ((JB_RATIO[d + 48] >> 2) * (z->step >> 2)) >> 12;
}
static float gx_ratio(float c) { float x = c * 0.000577623f; return 1.0f + x * (1.0f + x * (0.5f + x * 0.16666667f)); }   /* 2^(c/1200) */
static void gx_vibrato(gx_t *g, int len_samples) {      /* held notes: finger vibrato fades in after a moment */
    int blocks = len_samples / OP1_FX_BLOCK;
    g->vib = 0; g->vib_ph = 0;
    if (len_samples < 44100 * 40 / 100 || !human) { g->vib_max = 0; return; }
    g->vib_rate = (4.8f + hrand(140) / 100.0f) * OP1_FX_BLOCK / 44100.0f;      /* 4.8 .. 6.2 Hz, in cycles a block */
    g->vib_max = (14 + hrand(14)) * (len_samples > 44100 ? 1.3f : 1.0f);       /* cents, upward */
    g->vib_at = g->age + (int)(blocks * (0.25f + hrand(15) / 100.0f));         /* a quarter to 40% into the note */
    g->vib_ramp = 180 + hrand(160);                                             /* about 0.3 .. 0.5 s to full depth */
}
static void gx_start(jb_t *e, voice_t *v, const jbzone_t *z, int note, int len_samples, int prev_note, int gap) {
    gx_t *g = &GX[v - e->v];
    g->d = v->pk_d; g->z = z; g->note = note; g->age = 0; g->pend_wait = -1; g->slide = 0;
    int up = note - prev_note;
    /* a slide into the note: more on longer notes and on steps up from a note just played */
    int p = len_samples > 44100 / 2 ? 30 : len_samples > 44100 / 4 ? 16 : 0;
    if (gap < 4000 && up > 0 && up <= 4) p += 14;
    if (human && hrand(100) < p) {
        g->slide = (hrand(100) < 75 ? 100.0f : 200.0f) * (0.85f + hrand(30) / 100.0f);
        g->slide_k = 0.90f + hrand(40) / 1000.0f;       /* most of it gone in 30 .. 70 ms */
        v->pk_inc = (uint32_t)(gx_inc(z, note) / gx_ratio(g->slide));
    }
    gx_vibrato(g, len_samples);
}
static int gx_legato(voice_t *v, int note, int wait, int len_samples) {
    jb_t *e = &S[POS]; gx_t *g = &GX[v - e->v];
    if (g->d != v->pk_d || note - g->z->key > 5 || g->z->key - note > 5) return 0;  /* too far from this sample */
    g->pend_wait = wait; g->pend_note = note; g->pend_len = len_samples;
    v->len += (wait + len_samples) / OP1_FX_BLOCK;      /* the string keeps sounding through the new note */
    return 1;
}
static void web_voice(void *e_, void *v_) {
    jb_t *e = (jb_t *)e_; voice_t *v = (voice_t *)v_;
    gx_t *g = &GX[v - e->v];
    if (g->d != v->pk_d || !g->z) return;                /* not a melody guitar voice */
    g->age++;
    if (g->pend_wait >= 0) {
        g->pend_wait -= OP1_FX_BLOCK;
        if (g->pend_wait < 0) {                          /* the hammer-on lands: a quick glide, the note's own length */
            g->slide = (float)(g->pend_note - g->note) * -100.0f;
            g->slide_k = 0.55f; g->note = g->pend_note;
            v->len = g->pend_len / OP1_FX_BLOCK + 3; v->g = mul30(v->g, 30500);  /* a little softer than a picked note */
            gx_vibrato(g, g->pend_len);
            g->vib_at = g->age + (g->vib_at - g->age);
        }
    }
    if (g->slide > 0.5f || g->slide < -0.5f) g->slide *= g->slide_k; else g->slide = 0;
    float c = -g->slide;
    if (g->vib_max > 0 && g->age >= g->vib_at) {
        float k = (float)(g->age - g->vib_at) / (float)g->vib_ramp; if (k > 1) k = 1;
        g->vib_ph += g->vib_rate; if (g->vib_ph >= 1) g->vib_ph -= 1;
        c += g->vib_max * k * 0.5f * (1.0f - fsin(g->vib_ph + 0.25f));
    }
    v->pk_inc = (uint32_t)(gx_inc(g->z, g->note) * gx_ratio(c));
}
static int web_lead_note(void *e_, int note, int vel, int wait, int len_samples, int bpt_q8, int dur_ticks) {
    jb_t *e = (jb_t *)e_; (void)bpt_q8; (void)dur_ticks;
    if ((midi_route >> 4) & 1) mq_push(4, note, vel, wait, len_samples, 0);
    if (JL.level <= 0) return 1;
    if (note < 0) note = 0;
    if (note > 127) note = 127;
    int lead_sound = JL.sound, lead_level = JL.level;
    if (lead_sound == 2 && PKS.ok[PK_GLEAD]) {             /* the melody guitar: its own pack, an octave under the page
                                                           * (guitar sounds an octave below written), played like a player
                                                           * plays a head: see gx_* (slides, hammer-ons, vibrato) */
        static voice_t *prev; static const uint8_t *prev_d; static int prev_note, prev_end;
        int n2 = note - 12, vel2 = vel + 6 + htri(8) * human / 60; if (vel2 < 20) vel2 = 20; if (vel2 > 127) vel2 = 127;
        int lay = (60 + hrand(140)) * human / 60;         /* a little behind the beat */
        int start = (int)lead_clock + wait + lay, step = n2 - prev_note; if (step < 0) step = -step;
        int ours = prev && prev->active && prev->type == VT_PK && prev->pk_d == prev_d;
        /* a hammer-on or pull-off: the next note a tone or less away, straight after this one and short: the same
         * string keeps ringing at the new pitch, no new pick attack */
        if (ours && human && step >= 1 && step <= 2 && prev->len > 0 && start - prev_end < 2200 && start - prev_end > -2200
            && len_samples < 44100 * 45 / 100 && hrand(100) < 55 && gx_legato(prev, n2, wait + lay, len_samples)) {
            prev_note = n2; prev_end = start + len_samples;
            return 1;
        }
        const jbzone_t *pz = pk_zone(PK_GLEAD, n2, vel2);
        if (pz) {
            if (ours) { prev->len = 0; prev->rel = 30400; }    /* one line: lift the last finger */
            voice_t *pv = alloc_voice(e, JB_GTRV, JB_VOICES);
            for (int i = 0; i < 7; i++) { pv->ph[i] = 0; pv->inc[i] = 0; }
            for (int i = 0; i < 4; i++) { pv->pa[i] = 0; pv->pd[i] = 32767; }
            pv->hx = pv->hy = pv->hx2 = pv->hy2 = 0; pv->np = 0; pv->pitch = 0;
            pv->active = 1; pv->dec = 32767; pv->rel = 31400; pv->pl = 23800; pv->pr = 22500;
            const jbpack_t *pk = PKS.ok[PK_GLEAD];
            pv->type = VT_PK; pv->pk_d = pk_data(pk) + pz->off; pv->pk_len = (int32_t)pz->len; pv->pk_pos = 0;
            pv->pk_codec = pz->codec; pv->pk_pred = pz->pred; pv->pk_idx = pz->idx; pv->pk_loop = 0;
            pv->pk_inc = gx_inc(pz, n2);
            pv->pk_s0 = pk_next(pv); pv->pk_s1 = pk_next(pv); pv->pk_frac = 0;
            int dyn = 52 + ((vel2 * 76) >> 7);
            pv->g = mul30(dyn * G(GLEAD_PK_G), (lead_level * 40960) >> 15); pv->gprev = 0;
            pv->len = len_samples / OP1_FX_BLOCK + 3; if (pv->len < 8) pv->len = 8;
            pv->wait = wait + lay;
            gx_start(e, pv, pz, n2, len_samples, prev_note, start - prev_end);
            prev = pv; prev_d = pv->pk_d; prev_note = n2; prev_end = start + len_samples;
            return 1;
        }
    }
    if (lead_sound == 6) {                                 /* the recorded lead instrument (4 and 5 are left to the site's own build) */
        static voice_t *prev; static const uint8_t *prev_d;
        int vel2 = vel + htri(6) * human / 60; if (vel2 < 20) vel2 = 20; if (vel2 > 127) vel2 = 127;
        const jbzone_t *pz = pk_zone(PK_LEAD, note, vel2);
        if (pz) {
            if (prev && prev->active && prev->type == VT_PK && prev->pk_d == prev_d) { prev->len = 0; prev->rel = 29500; }   /* one line: the last note lets go */
            voice_t *pv = alloc_voice(e, JB_GTRV, JB_VOICES);
            for (int i = 0; i < 7; i++) { pv->ph[i] = 0; pv->inc[i] = 0; }
            for (int i = 0; i < 4; i++) { pv->pa[i] = 0; pv->pd[i] = 32767; }
            pv->hx = pv->hy = pv->hx2 = pv->hy2 = 0; pv->np = 0; pv->pitch = 0;
            pv->active = 1; pv->dec = 32767; pv->rel = 30600; pv->pl = 24300; pv->pr = 22000;
            int d = note - pz->key; if (d < -48) d = -48; if (d > 48) d = 48;
            const jbpack_t *pk = PKS.ok[PK_LEAD];
            pv->type = VT_PK; pv->pk_d = pk_data(pk) + pz->off; pv->pk_len = (int32_t)pz->len; pv->pk_pos = 0;
            pv->pk_codec = pz->codec; pv->pk_pred = pz->pred; pv->pk_idx = pz->idx;
            pv->pk_loop = pz->codec == 2 && pz->pred > 0 ? pz->pred * 16 : 0;      /* PCM zones: pred = loop start / 16 */
            pv->pk_inc = ((JB_RATIO[d + 48] >> 2) * (pz->step >> 2)) >> 12;
            pv->pk_s0 = pk_next(pv); pv->pk_s1 = pk_next(pv); pv->pk_frac = 0;
            int dyn = 40 + ((vel2 * 88) >> 7);
            pv->g = mul30(dyn * G(LEAD_PK_G), (lead_level * 40960) >> 15); pv->gprev = 0;
            pv->len = len_samples / OP1_FX_BLOCK; if (pv->len < 6) pv->len = 6;
            pv->wait = wait + (150 + hrand(260)) * human / 60;        /* a horn lays back */
            prev = pv; prev_d = pv->pk_d;
            return 1;
        }
    }
#ifdef JB_TRUMPET
    if (lead_sound == 4) { trumpet_on(note, vel, wait, len_samples); return 1; }
#endif
    return 0;                                              /* jb_lead.c: horn, piano, guitar, vibes, bass */
}
#ifdef JB_TRUMPET
/* the muted trumpet: six 2 s recordings at 22.05 kHz (the second half loops), the nearest one resampled; notes ring
 * over each other. Float: web only. */
#include "trumpet-data.h"
static const int trumpet_roots[6] = {58, 60, 68, 74, 77, 81};
typedef struct { int on, rel, wait, len, zone; float pos, step, env, vel; } tvoice_t;
#define NTV 4
static tvoice_t TV[NTV]; static int tv_rr;
static float note_hz(int n) { float f = 440.0f; while (n > 69) { f *= 1.0594630943592953f; n--; } while (n < 69) { f /= 1.0594630943592953f; n++; } return f; }
static void trumpet_on(int note, int vel, int wait, int len_samples) {
    tv_rr = (tv_rr + 1) % NTV; tvoice_t *v = &TV[tv_rr];
    int zone = 0;
    while (zone < 5 && 2 * note > trumpet_roots[zone] + trumpet_roots[zone + 1]) zone++;
    v->zone = zone; v->pos = 0; v->step = 0.5f * note_hz(note) / note_hz(trumpet_roots[zone]);
    v->env = 1; v->vel = 0.35f + 0.65f * vel / 127.0f;
    v->wait = wait; v->len = len_samples; v->rel = 0; v->on = 1;
}
static int web_lead_render(void *e_, int32_t *L, int32_t *R) {
    (void)e_;
    float gl = JL.level * 1.1287f, gr = gl * 0.5f / 0.62f;   /* as jb_lead.c's voices on the bus */
    int any = 0;
    for (int i = 0; i < NTV; i++) {
        tvoice_t *v = &TV[i];
        if (!v->on) continue;
        any = 1;
        for (int n = 0; n < OP1_FX_BLOCK; n++) {
            if (v->wait > 0) { v->wait--; continue; }
            int k = (int)v->pos; float fr = v->pos - k;
            const int16_t *pcm = trumpet_pcm[v->zone];
            int next = k + 1 == 44100 ? 22050 : k + 1;
            float s = (pcm[k] + (pcm[next] - pcm[k]) * fr) * (1.0f / 32768.0f) * v->env * v->vel;
            v->pos += v->step; if (v->pos >= 44100) v->pos -= 22050;
            if (!v->rel && --v->len <= 0) v->rel = 1;
            if (v->rel) v->env *= 0.997f;
            if (v->env < 0.0005f) { v->on = 0; break; }
            L[n] += (int32_t)(s * gl); R[n] += (int32_t)(s * gr);
        }
    }
    return any;
}
#endif
static void web_tick(void *ev_, int bpt_q8) {           /* MIDI clock: the engine's 12 ticks a beat -> MIDI's 24 */
    jb_t *e = (jb_t *)ev_; (void)bpt_q8;
    if (e != &S[POS]) return;
    if (midi_clock && (e->state == ST_PLAY || e->state == ST_COUNT)) {
        int32_t spt_s = e->spt >> 14; mq_push(0, 0, 1, 0, 0, 1); mq_push(0, 0, 1, spt_s / 2, 0, 1);
    }
}

/* ------------------------------------------------------------------ more feels; trading with the drums
 * The engine's bar generator asks first (JB_GEN_HOOK): returning 1 means this bar is written here. The band's own
 * players are reused where they fit (walking bass, comping, the bossa clave for samba); the new parts are the drum
 * grooves, the samba and even-eighth bass, and the drum solos. */
enum { XF_TWO = 3, XF_TWO_FOUR, XF_SHUFFLE, XF_SAMBA, XF_EVEN };
static void crash_in(jb_t *e) { if (e->crash_next) { add(e, 0, I_DRUMS, D_CRASH, 90, 1); add(e, 0, I_DRUMS, D_KICK, 80, 1); e->crash_next = 0; } }
static void straighten(jb_t *e, int from) {              /* swung 8ths (tick 8 of the beat) to straight (6); 4 to 3 */
    for (int i = from; i < e->nev; i++) { int t = e->ev[i].tick % JB_TPB; if (t == 8) e->ev[i].tick -= 2; else if (t == 4) e->ev[i].tick -= 1; }
}
static void fill_into(jb_t *e, int step) {               /* the last beat: a fill into the next section */
    int end = e->tpbar;
    for (int t = end - 12, i = 0; t < end; t += step, i++) add(e, t, I_DRUMS, i < 2 ? D_SNARE : i < 3 ? D_TOMH : D_TOML, 58 + i * 10, 1);
    e->crash_next = 1;
}
static void drums_shuffle(jb_t *e) {                     /* the shuffle: ride on the triplet, backbeat, kick on 1 and 3 */
    crash_in(e);
    for (int b = 0; b < e->nb; b++) {
        int t = b * 12;
        add(e, t, I_DRUMS, D_RIDE, 86 + irand(e, 10), 1);
        add(e, t + 8, I_DRUMS, D_RIDE, 62 + irand(e, 10), 1);
        if (b & 1) { add(e, t, I_DRUMS, D_SNARE, 90 + irand(e, 10), 1); add(e, t, I_DRUMS, D_HAT, 60, 1); }
        else add(e, t, I_DRUMS, D_KICK, 72 + irand(e, 8), 1);
        if (chance(e, 180)) add(e, t + 8, I_DRUMS, D_KICK, 46, 1);
    }
    if ((e->bar + 1) % 8 == 0) fill_into(e, 4);
}
static void drums_samba(jb_t *e) {                       /* straight 16ths on the shaker, surdo kick on 2, cross-stick */
    static const uint8_t st[4] = {6, 15, 30, 39};
    int end = e->tpbar;
    crash_in(e);
    for (int t = 0; t < end; t += 3) add(e, t, I_DRUMS, D_SHAKER, (t % 12 == 0 ? 70 : t % 6 == 0 ? 58 : 44) + irand(e, 8), 1);
    for (int h = 0; h * 24 < end; h++) {
        add(e, h * 24, I_DRUMS, D_KICK, 52, 1);
        if (h * 24 + 9 < end) add(e, h * 24 + 9, I_DRUMS, D_KICK, 40, 1);
        if (h * 24 + 12 < end) add(e, h * 24 + 12, I_DRUMS, D_KICK, 84, 1);
    }
    for (int i = 0; i < 4; i++) if (st[i] < end) add(e, st[i], I_DRUMS, D_STICK, 60 + irand(e, 12), 1);
    if ((e->bar + 1) % 8 == 0) fill_into(e, 3);
}
static void drums_even(jb_t *e) {                        /* even eighths: hat 8ths, backbeat, a kick that moves */
    int end = e->tpbar;
    crash_in(e);
    for (int t = 0; t < end; t += 6) add(e, t, I_DRUMS, D_HAT, (t % 12 == 0 ? 78 : 56) + irand(e, 8), 1);
    for (int b = 1; b < e->nb; b += 2) add(e, b * 12, I_DRUMS, D_SNARE, 92 + irand(e, 8), 1);
    add(e, 0, I_DRUMS, D_KICK, 88, 1);
    if (18 < end) add(e, 18, I_DRUMS, D_KICK, 70, 1);
    if (24 < end) add(e, 24, I_DRUMS, D_KICK, chance(e, 500) ? 80 : 60, 1);
    if (30 < end && chance(e, 350)) add(e, 30, I_DRUMS, D_KICK, 62, 1);
    if (chance(e, 300)) add(e, 21, I_DRUMS, D_SNARE, 30, 1);
    if (45 < end && chance(e, 300)) add(e, 45, I_DRUMS, D_SNARE, 30, 1);
    if ((e->bar + 1) % 8 == 0) fill_into(e, 3);
}
static void bass_samba(jb_t *e, const chord_t *c) {      /* each half bar: root (dotted 8th), a 16th pickup, the fifth on 2 */
    const int lo = 28, hi = 48; int last = e->bass_last;
    for (int h = 0; h * 24 < e->tpbar; h++) {
        chord_t ch = c[h * 2];
        int r = nearest(ch.root, last, lo, hi), f = nearest(pcof(ch.root + fifth(ch)), r - 5, lo, hi);
        add(e, h * 24, I_BASS, r, 100, 8);
        if (h * 24 + 12 < e->tpbar) { add(e, h * 24 + 9, I_BASS, r, 70, 2); add(e, h * 24 + 12, I_BASS, f, 90, 10); }
        last = f;
    }
    e->bass_last = last;
}
static void bass_even(jb_t *e, const chord_t *c) {       /* even eighths: root on 1 and the and of 2, then 3 */
    const int lo = 28, hi = 48; int last = e->bass_last;
    int r = nearest(c[0].root, last, lo, hi);
    add(e, 0, I_BASS, r, 100, 10);
    if (18 < e->tpbar) add(e, 18, I_BASS, r, 80, 5);
    if (24 < e->tpbar) {
        int n = ceq(c[2], c[0]) ? nearest(pcof(c[0].root + fifth(c[0])), r, lo, hi) : nearest(c[2].root, r, lo, hi);
        add(e, 24, I_BASS, n, 92, 10); last = n;
        if (42 < e->tpbar && chance(e, 600)) { int o = fold(n + 12, lo, hi + 12); add(e, 42, I_BASS, o, 72, 4); }
    }
    e->bass_last = last;
}
static void drums_solo(jb_t *e) {                        /* trading: the drummer's bars, phrases on the triplet grid */
    static const uint8_t kit[6] = {D_SNARE, D_SNARE, D_TOMH, D_TOML, D_KICK, D_SNARE};
    int end = e->tpbar, first = e->bar % trade == 0, last = (e->bar + 1) % trade == 0;
    if (first) { add(e, 0, I_DRUMS, D_CRASH, 96, 1); add(e, 0, I_DRUMS, D_KICK, 90, 1); }
    for (int b = 1; b < e->nb; b += 2) add(e, b * 12, I_DRUMS, D_HAT, 64, 1);       /* the hi-hat foot keeps 2 and 4 */
    int dense = 380 + 120 * (e->bar % trade);            /* building through the solo */
    for (int t = first ? 4 : 0; t < (last ? end - 12 : end); t += 4) {
        if (!chance(e, t % 12 == 0 ? dense : dense - 150)) continue;
        int d = kit[irand(e, 6)];
        add(e, t, I_DRUMS, d, 52 + irand(e, 46) + (t % 12 == 0 ? 10 : 0), 1);
        if (d != D_KICK && chance(e, 200)) add(e, t, I_DRUMS, D_KICK, 60, 1);
    }
    if (last) fill_into(e, 4);
}
static int trading_now(jb_t *e) {                        /* the drums' turn: a solo chorus (no melody), every other 4 or 8 */
    if (!trade || e->kind != BK_CHART || e->state != ST_PLAY || e->bar < 0) return 0;
    int c = e->chorus < 1 ? 1 : e->chorus > 32 ? 32 : e->chorus;
    if ((JL.mask >> (c - 1)) & 1) return 0;
    return (e->bar / trade) & 1;
}
static int web_gen(void *ev) {
    jb_t *e = ev;
    if (trading_now(e)) { drums_solo(e); return 1; }
    int f = xfeel;
    if (f == XF_TWO_FOUR && e->chorus > 1) f = 0;
    if (!f) return 0;
    chord_t c[5]; for (int b = 0; b < 4; b++) c[b] = cur_chord(e, b);
    c[e->nb] = next_chord(e);
    switch (f) {
    case XF_TWO: case XF_TWO_FOUR:
        gen_drums(e);
        if (e->nb == 3) bass_waltz_two(e, c, 28, 50); else bass_two_feel(e, c, 28, 50);
        gen_piano(e); gen_guitar(e); break;
    case XF_SHUFFLE: drums_shuffle(e); gen_bass(e); gen_piano(e); gen_guitar(e); break;
    case XF_SAMBA: { drums_samba(e); bass_samba(e, c); int sb = e->bossa; e->bossa = 1; gen_piano(e); gen_guitar(e); e->bossa = sb; break; }
    case XF_EVEN: { drums_even(e); bass_even(e, c); int n0 = e->nev; gen_piano(e); gen_guitar(e); straighten(e, n0); break; }
    }
    return 1;
}

/* a tap on the score: cue that bar's downbeat inside the current chorus */
EXPORT(jbw_seek) void jbw_seek(int bar) {
    jb_t *e = E();
    if (e->state == ST_STOP || bar < 0 || bar >= e->nbars) return;
    for (int i = 0; i < JB_VOICES; i++) e->v[i].active = 0;
    jl_silence();
#ifdef JB_TRUMPET
    for (int i = 0; i < NTV; i++) TV[i].on = 0;
#endif
    e->state = e->s_state = ST_PLAY;
    e->bar = e->s_bar = bar;
    e->tick = e->s_beat = 0;
    e->acc = e->spt;
    e->kind = BK_CHART;
    e->jump = -1;
    e->ending = e->tag_i = e->pv_ok = e->skip_down = e->crash_next = e->gv = 0;
    make_bar(e, &e->vb, bar, BK_CHART, e->shift, 0);
    plan_next(e);
}

/* ------------------------------------------------------------------ audio */
EXPORT(jbw_render) void jbw_render(void) {              /* 128 frames into OUTL / OUTR, floats */
    mq_n = 0; lead_clock += 128;
    for (int h = 0; h < 2; h++) {
        mq_base = h * OP1_FX_BLOCK;
        int16_t l[OP1_FX_BLOCK] = {0}, r[OP1_FX_BLOCK] = {0};
        FX_jazzband.render_stereo(POS, l, r, knobs);
        for (int n = 0; n < OP1_FX_BLOCK; n++) { OUTL[h * 64 + n] = l[n] * (1.0f / 32768.0f); OUTR[h * 64 + n] = r[n] * (1.0f / 32768.0f); }
    }
}

#ifdef __wasm__
/* memcpy / memset for struct copies (no libc) */
void *memcpy(void *d, const void *s, unsigned long n) { uint8_t *a = d; const uint8_t *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int c, unsigned long n) { uint8_t *a = d; while (n--) *a++ = (uint8_t)c; return d; }
void *memmove(void *d, const void *s, unsigned long n) {
    uint8_t *a = d; const uint8_t *b = s;
    if (a < b) while (n--) *a++ = *b++; else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
#endif

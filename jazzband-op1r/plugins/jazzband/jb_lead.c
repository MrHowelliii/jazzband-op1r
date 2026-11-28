/* jb_lead.c - the melody: a lead line played on the band's own ticks, so lead and band never drift.
 *
 * Shared by the OP-1 plugin and the web / iOS builds (web/jb_web.c): jazzband.c includes it when JB_LEAD is defined.
 * Integer arithmetic only (the OP-1's Blackfin has no FPU), no libc, no allocation.
 *
 * Notes are (bar, t, d, pitch, velocity) with t and d in 48ths of a quarter note from the bar start, already swung
 * for the feel, sorted by bar then t. The pickup is a separate list timed from the start of the count-in bar. On
 * each band tick (12 a beat) the notes inside the tick start, delayed by their fraction of it, so the lead stays
 * sample-locked to the band, also when the tempo changes. A bitmask says which choruses have the melody (head in
 * and out; the choruses between are for solos).
 *
 * Sounds: 0 horn (band-limited saw, resonant low-pass, delayed vibrato, legato), 1 the piano pack, 2 the guitar pack,
 * 3 vibes (two-operator FM bell, motor tremolo), 5 the bass pack. The lead mixes into the band bus, under the band
 * volume.
 *
 * A build can take notes first (JL_NOTE_HOOK(e, note, vel, wait, len_samples, bpt_q8, dur_ticks) returns 1 when it
 * played the note itself: the web build's MIDI out, recorded sax and melody guitar) and ask for notes while the lead
 * is silent (JL_WANT_NOTES), and render voices of its own into the bus (JL_RENDER_HOOK(e, L, R) returns 1 while one
 * sounds). */
#ifndef JB_LEAD_C
#define JB_LEAD_C

typedef struct { uint16_t bar, t, d; uint8_t p, v; } jl_note_t;   /* 8 bytes: the web page writes these directly */

#define JL_NV 4                                            /* synth voices: the horn uses one, vibes ring over 4 */
typedef struct {
    int8_t on, rel, kind;
    int32_t wait, len, age;                                /* samples: before start, gate, since start */
    uint32_t ph, ph2, vph;                                 /* phases, turns in Q32 */
    uint32_t inc, glide;                                   /* target and current phase increment (Q32 turns a sample) */
    int32_t env;                                           /* Q28 */
    int32_t lp, bp;                                        /* state-variable filter, Q15 signal */
    int32_t vel;                                           /* Q15 */
} jl_voice_t;

static struct {
    const jl_note_t *notes, *pick; int n, npick;
    uint16_t first[JB_MAXBARS + 1];                        /* notes of bar b: first[b] .. first[b + 1] */
    uint32_t mask;                                         /* bit c-1: the lead plays in chorus c (beyond 32: bit 31) */
    int sound, level, oct;                                 /* level: 0..32767 (0 = silent) */
    jl_voice_t v[JL_NV]; int rr;
    uint32_t rng;
} JL = { 0, 0, 0, 0, {0}, 0xFFFFFFFFu, 0, 26000, 0, {{0}}, 0, 12345u };

#ifndef JL_WANT_NOTES
#define JL_WANT_NOTES 0
#endif

/* notes sorted by bar then t; the arrays must stay valid while they play */
static void jl_set(const jl_note_t *notes, int n, const jl_note_t *pick, int npick) {
    JL.notes = notes; JL.n = n < 0 ? 0 : n > 65535 ? 65535 : n; JL.pick = pick; JL.npick = npick < 0 ? 0 : npick;
    int k = 0;
    for (int b = 0; b <= JB_MAXBARS; b++) { while (k < JL.n && notes[k].bar < b) k++; JL.first[b] = (uint16_t)k; }
}
static void jl_sound(int s, int level, int oct) { JL.sound = s; JL.level = level < 0 ? 0 : level > 32767 ? 32767 : level; JL.oct = oct; }
static void jl_silence(void) { for (int i = 0; i < JL_NV; i++) JL.v[i].on = 0; }
static void jl_release(void) { for (int i = 0; i < JL_NV; i++) if (JL.v[i].on) { JL.v[i].rel = 1; if (JL.v[i].wait > 0) JL.v[i].on = 0; } }

/* x * f, f in Q16 (0 <= f < 32768), without 32-bit overflow */
static inline int32_t jl_m16(int32_t x, int32_t f) { return (x >> 16) * f + (int32_t)(((uint32_t)x & 0xFFFFu) * (uint32_t)f >> 16); }
/* x * f, f in Q15 (0 <= f < 65536) */
static inline int32_t jl_m15(int32_t x, int32_t f) { return (x >> 15) * f + (int32_t)(((uint32_t)x & 0x7FFFu) * (uint32_t)f >> 15); }
static inline int32_t jl_sin(uint32_t ph) {               /* Q15, linear between the 8192 table points */
    int32_t i = (int32_t)(ph >> 19), fr = (int32_t)((ph >> 4) & 0x7FFF);
    int32_t a = op1_sin(i & 8191), b = op1_sin((i + 1) & 8191);
    return a + (((b - a) * fr) >> 15);
}
/* the phase increment of a MIDI note: the octave above note 120, shifted down */
static const uint32_t JL_TOP[12] = { 815363807u, 863847862u, 915214929u, 969636441u, 1027294024u, 1088380105u,
                                     1153098554u, 1221665363u, 1294309365u, 1371273005u, 1452813141u, 1539201906u };
static uint32_t jl_inc(int note) { if (note < 0) note = 0; if (note > 127) note = 127; return JL_TOP[note % 12] >> (10 - note / 12); }

static void jl_note_on(jb_t *e, int note, int vel, int wait, int len_samples, int32_t bpt_q8, int dur_ticks) {
    if (note < 0) note = 0;
    if (note > 127) note = 127;
    if (JL.sound == 1 || JL.sound == 2 || JL.sound == 5) {   /* a band voice from the piano, guitar or bass pack, at the lead level */
        int inst = JL.sound == 1 ? I_PIANO : JL.sound == 2 ? I_GUITAR : I_BASS, li = inst;   /* lvl[]: bass 1, piano 2, guitar 3 */
        int32_t keep = e->lvl[li];
        e->lvl[li] = (JL.level * 40960) >> 15;
        int sn = e->strum_n; e->strum_n = 0;
        ev_t ev = { 0, (uint8_t)inst, (uint8_t)note, (uint8_t)vel, (uint8_t)(dur_ticks < 1 ? 1 : dur_ticks > 255 ? 255 : dur_ticks) };
        int32_t g0[JB_VOICES]; const uint8_t *d0[JB_VOICES]; uint8_t a0[JB_VOICES];
        for (int i = 0; i < JB_VOICES; i++) { a0[i] = e->v[i].active; g0[i] = e->v[i].g; d0[i] = e->v[i].pk_d; }
        trigger(e, &ev, bpt_q8);
        for (int i = 0; i < JB_VOICES; i++) {            /* the new voice: start it inside the tick, in the centre */
            voice_t *v = &e->v[i];
            if (v->active && (!a0[i] || v->g != g0[i] || v->pk_d != d0[i])) { v->wait = wait; v->pl = v->pr = 23170; }
        }
        e->strum_n = sn; e->lvl[li] = keep;
        (void)len_samples;
        return;
    }
    int kind = JL.sound == 3 ? 3 : 0;
    jl_voice_t *v = &JL.v[0];                              /* horn: monophonic, the newest note takes the voice (legato) */
    if (kind == 3) { JL.rr = (JL.rr + 1) % JL_NV; v = &JL.v[JL.rr]; }   /* vibes: notes ring over each other */
    int legato = kind == 0 && v->on && !v->rel && v->age > 0 && v->kind == 0;
    v->kind = (int8_t)kind;
    v->wait = wait; v->len = len_samples; v->rel = 0;
    v->vel = 11469 + ((21299 * vel) >> 7);                /* 0.35 + 0.65 * vel / 127, Q15 */
    v->inc = jl_inc(note);
    if (!legato) { v->glide = v->inc; v->age = 0; v->env = 0; v->ph = v->ph2 = v->vph = 0; v->lp = v->bp = 0; }
    v->on = 1;
}

/* the band's tick (jazzband.c do_tick): the notes inside it */
static void jl_tick(jb_t *e, int32_t bpt_q8) {
    if (e != &S[OP1_FX_MASTER] || !JL.notes) return;
    if (JL.level <= 0 && !(JL_WANT_NOTES)) return;
    const jl_note_t *a = 0; int n = 0;
    if (e->state == ST_COUNT) { a = JL.pick; n = JL.npick; }
    else if (e->state == ST_PLAY && e->kind == BK_CHART && e->bar >= 0 && e->bar < e->nbars) {
        int c = e->chorus < 1 ? 1 : e->chorus > 32 ? 32 : e->chorus;
        if (!((JL.mask >> (c - 1)) & 1)) return;
        a = JL.notes + JL.first[e->bar]; n = JL.first[e->bar + 1] - JL.first[e->bar];
    } else return;
    if (!a) return;
    int lo = e->tick * 4, hi = lo + 4;
    int32_t spt_s = e->spt >> 14;                         /* samples per engine tick */
    for (int i = 0; i < n; i++) {
        if (a[i].t < lo || a[i].t >= hi) continue;
        int wait = (a[i].t - lo) * spt_s / 4;
        int len = a[i].d * spt_s / 4;                     /* < 2^31: d < 2^16, spt_s < 2^15 */
        int note = a[i].p + e->transpose + e->shift + 12 * JL.oct;
#ifdef JL_NOTE_HOOK
        if (JL_NOTE_HOOK(e, note, a[i].v, wait, len, bpt_q8, (a[i].d + 2) / 4)) continue;
#endif
        if (JL.level > 0) jl_note_on(e, note, a[i].v, wait, len, bpt_q8, (a[i].d + 2) / 4);
    }
}

/* one block into the band bus (jazzband.c band_block); returns 1 while a voice sounds */
static int jl_render(jb_t *e, int32_t *L, int32_t *R) {
    if (e != &S[OP1_FX_MASTER]) return 0;
    /* the web build's float lead was 0.62 (left) and 0.5 (right) of full scale x level; on the bus that is
     * x 1.1287 before the band's 0.6 and its volume (30000 on the web) */
    int32_t gl = (JL.level * 36987) >> 15, gr = (gl * 26425) >> 15;
    int any = 0;
#ifdef JL_RENDER_HOOK
    if (JL_RENDER_HOOK(e, L, R)) any = 1;
#endif
    for (int vi = 0; vi < JL_NV; vi++) {
        jl_voice_t *v = &JL.v[vi];
        if (!v->on) continue;
        any = 1;
        /* per block: the filter's base cutoff and the vibrato depth (the horn) */
        int32_t base = 1634 + (int32_t)(v->glide / 13038u);  /* 2 pi (350 + 1.6 f) / 44100, Q15 */
        if (base > 32767) base = 32767;
        int32_t vdep = v->age > 11000 ? (v->age < 30000 ? 197 * (v->age - 11000) / 19000 : 197) : 0;   /* 0.006 */
        for (int n = 0; n < OP1_FX_BLOCK; n++) {
            if (v->wait > 0) { v->wait--; continue; }
            int32_t s;
            if (v->kind == 3) {                           /* vibes */
                if (v->age == 0) v->env = 1 << 28;
                v->env -= ((v->env >> 10) * (v->rel ? 5872 : 671)) >> 14;   /* x 0.99965 / 0.99996 */
                int32_t e15 = v->env >> 13;
                int32_t mod = (((jl_sin(v->ph2) * e15) >> 15) * 5898) >> 15;   /* 1.2 x 0.15 of a turn */
                s = (jl_sin(v->ph + ((uint32_t)mod << 17)) * e15) >> 15;
                s = (s * (26214 + ((jl_sin(v->vph) * 6554) >> 15))) >> 15;     /* x (0.8 + 0.2 sin) */
                v->ph += v->inc; v->ph2 += v->inc << 2; v->vph += 535654u;
                if (v->env < (1 << 28) / 2000) { v->on = 0; break; }
            } else {                                      /* horn */
                int32_t a = v->rel ? 59 : v->age < 1200 ? 105 : 26;           /* Q16: 0.0009, 0.0016, 0.0004 */
                int32_t tgt = v->rel ? 0 : v->age < 9000 ? 1 << 28 : 220117156;  /* 0.82 */
                v->env += jl_m16(tgt - v->env, a);
                v->glide += (uint32_t)jl_m16((int32_t)(v->inc - v->glide), 262);   /* 0.004 */
                uint32_t inc = v->glide;
                if (vdep) {
                    int32_t vb = (jl_sin(v->vph) * vdep) >> 15;
                    inc += (uint32_t)(((int32_t)(inc >> 8) * vb) >> 7);   /* x (1 + vibrato) */
                }
                v->vph += 506436u;                        /* 5.2 Hz */
                v->ph += inc;
                uint32_t t = v->ph;
                int32_t saw = (int32_t)(t >> 16) - 32768;  /* Q15 */
                uint32_t q = inc >> 15;
                if (q) {                                  /* polyBLEP around the wrap */
                    if (t < inc) { int32_t x = (int32_t)(t / q); if (x > 32767) x = 32767; saw -= 2 * x - ((x * x) >> 15) - 32768; }
                    else if (t > (uint32_t)0 - inc) { int32_t x = -(int32_t)(((uint32_t)0 - t) / q); if (x < -32767) x = -32767; saw -= ((x * x) >> 15) + 2 * x + 32768; }
                }
                JL.rng = JL.rng * 1664525u + 1013904223u;
                int32_t e15 = v->env >> 13;
                int32_t x = ((saw * 26214) >> 15) + (((((int32_t)JL.rng >> 16) * 1311) >> 15) * e15 >> 15);   /* 0.8 saw, 0.04 noise */
                int32_t m = 11469 + ((((e15 * v->vel) >> 15) * 42598) >> 15);   /* 0.35 + 1.3 env vel */
                int32_t g = (base * m) >> 15; if (g > 29491) g = 29491;
                v->lp += jl_m15(v->bp, g);
                int32_t hp = x - v->lp - jl_m15(v->bp, 29491);
                v->bp += jl_m15(hp, g);
                int32_t amp = (((e15 * v->vel) >> 15) * 29491) >> 15;         /* env vel 0.9 */
                s = jl_m15(v->lp, amp);
                if (v->rel && v->env < (1 << 28) / 2000) { v->on = 0; break; }
            }
            v->age++;
            if (!v->rel && --v->len <= 0) v->rel = 1;
            L[n] += jl_m15(s, gl); R[n] += jl_m15(s, gr);
        }
    }
    return any;
}
#endif

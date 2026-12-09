#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <input/input.h>
#include <storage/storage.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SAVE_DIR "/ext/apps_data/chord_seq"
#define SAVE_PATH SAVE_DIR "/chord_seq.bin"
#define SAVE_MAGIC 0xC4D50008UL
#define MAX_STEPS 64
#define SPLASH_FRAMES 48
#define PI 3.14159265f
#define N_PRESETS 14
#define MAX_VOICE 4
#define N_VOICES (N_PRESETS + MAX_VOICE)

enum {
    IT_KEY, IT_MODE, IT_VOICE, IT_WAVE, IT_WAVEED, IT_OCT, IT_GATE, IT_VOL,
    IT_ATK, IT_DEC, IT_SUS, IT_REL, IT_VIB, IT_VIBSPD, IT_ECHO, IT_ECHOLVL,
    IT_BASS, IT_HUMAN, IT_ARPSPD, IT_ARPPAT, IT_ARPOCT, IT_BPM, IT_SWING,
    IT_DRUMS, IT_DRUMPAT, IT_DRUMVOL, IT_KICKP,
    IT_SPREAD, IT_INV, IT_GLIDE,
    IT_BARS, IT_CLEAR, IT_RESET,
    N_ITEMS
};

static const char* NOTE_NAMES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char* MODE_NAMES[3] = {"Major", "Minor", "Dorian"};
static const char* MODE_SHORT[3] = {"Maj", "Min", "Dor"};
static const char* WAVE_NAMES[6] = {"Square", "Triangle", "Saw", "Sine", "Drop", "User"};
static const char* PAT_NAMES[5] = {"Up", "Down", "Alberti", "Boom-chick", "Random"};
static const char* INV_NAMES[3] = {"Root", "1st", "2nd"};
static const char* ROMAN[7] = {"I", "II", "III", "IV", "V", "VI", "VII"};
static const char* VOICE_NAMES[N_VOICES] = {
    "Chip", "Pluck", "Organ", "Bell", "Bass", "Lead", "Pad", "Metal",
    "Strings", "Flute", "Acid", "Rhodes", "Xylo", "Wobble",
    "USR1", "USR2", "USR3", "USR4"};
static const char* DRUMPAT_NAMES[4] = {"Basic", "4Floor", "BoomBap", "Break"};
static const char* ITEM_NAMES[N_ITEMS] = {
    "Key", "Mode", "Voice", "Wave", "Wave editor", "Octave", "Gate", "Volume",
    "Attack", "Decay", "Sustain", "Release", "Vibrato", "Vib speed",
    "Echo", "Echo level", "Bass", "Humanize", "Arp speed", "Arp pattern", "Arp octaves",
    "Tempo", "Swing", "Drums", "Drum pattern", "Drum volume", "Kick pitch",
    "Spread", "Inversion", "Glide",
    "Loop bars", "Clear loop", "Reset all"};

/* Scales are generated from interval tables, chords are stacked thirds in the scale */
static const uint8_t SCALES[3][7] = {
    {0, 2, 4, 5, 7, 9, 11},
    {0, 2, 3, 5, 7, 8, 10},
    {0, 2, 3, 5, 7, 9, 10},
};
/* arrow order: up, right, down, left. ids 0..6 = scale degrees, 7 = V7 */
static const int8_t KEY_CHORD[2][4] = {{0, 3, 4, 5}, {1, 2, 6, 7}};
static const uint8_t GATE_PCT[4] = {25, 50, 75, 100};
static const uint8_t BARS[3] = {1, 2, 4};

/* drum patterns: kick / snare / hat as 16-step bitmasks */
static const uint16_t DRUM_PATS[4][3] = {
    {0x0501, 0x1010, 0x4444}, /* Basic */
    {0x1111, 0x0040, 0xAAAA}, /* 4Floor */
    {0x0001, 0x1010, 0x5555}, /* BoomBap */
    {0x0441, 0x00A0, 0x6DB6}, /* Break */
};

/* voice patch: everything that shapes the sound of one note */
typedef struct {
    uint8_t wave;     /* 0 square, 1 triangle, 2 saw, 3 sine, 4 drop */
    uint8_t atk;      /* attack ms */
    uint16_t dec;     /* decay ms */
    uint8_t sus;      /* sustain % */
    uint16_t rel;     /* release ms */
    uint8_t vib;      /* vibrato depth % of freq */
    uint8_t vibspd;   /* vibrato speed Hz */
    uint8_t echo;     /* echo delay in arp substeps */
    uint8_t echo_lvl; /* echo level % */
    uint8_t bass;     /* bass layer volume 0-10 */
    uint8_t human;    /* humanize % */
    uint8_t uenv[16]; /* user wave shape: 16 points, 0..100 */
} Patch;

static const Patch PRESETS[N_PRESETS] = {
    /* wave atk dec sus rel  vib vibspd echo echolvl bass human */
    {0, 4, 40, 70, 40,   0, 0, 0, 0,   0, 0, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},   /* Chip  */
    {2, 2, 60, 0, 60,    0, 0, 2, 50,  0, 0, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},   /* Pluck */
    {3, 10, 120, 70, 60, 0, 0, 0, 0,   8, 0, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},   /* Organ */
    {4, 2, 30, 10, 300,  2, 5, 0, 0,   0, 0, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},   /* Bell  */
    {0, 6, 100, 60, 60,  0, 0, 0, 0,   10, 0, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},  /* Bass  */
    {1, 8, 90, 80, 80,   0, 0, 0, 0,   0, 0, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},   /* Lead  */
    {2, 40, 150, 70, 300, 0, 0, 0, 0,  0, 0, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},   /* Pad   */
    {3, 2, 20, 0, 20,    3, 4, 2, 40,  4, 0, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},   /* Metal */
    {2, 25, 100, 80, 200, 0, 0, 0, 0,   6, 10, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},  /* Strings */
    {3, 20, 40, 90, 80,  4, 5, 0, 0,    0, 0, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},   /* Flute  */
    {0, 0, 30, 30, 40,  10, 8, 2, 40,   8, 0, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},   /* Acid   */
    {3, 4, 120, 45, 150, 0, 0, 2, 30,   4, 0, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},   /* Rhodes */
    {4, 0, 15, 0, 120,  0, 0, 0, 0,     0, 10, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},  /* Xylo   */
    {0, 5, 60, 85, 80,  12, 3, 0, 0,    6, 0, {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}},   /* Wobble */
};

typedef struct {
    uint8_t key, mode, oct, gate, vol, arp_speed, arp_pat, bpm, swing, drums, drum_pat, bars;
    uint8_t spread, inv, glide, arp_oct, drum_vol, kick_p;
    uint8_t voice;
    Patch p;
} Settings;

typedef struct {
    uint32_t magic;
    Settings s;
    int8_t ev[MAX_STEPS];
} SaveData;

typedef enum { LoopStop, LoopRec, LoopPlay } LoopState;

typedef struct {
    Settings s;
    int8_t ev[MAX_STEPS];

    volatile int8_t live;
    volatile int8_t loop_chord;
    volatile uint8_t looper;
    volatile bool retrig, resync, stop_audio;
    volatile uint8_t lpos, gstep;
    volatile uint32_t step_t, step_ms, beat_count;
    volatile float level;

    bool au_speaker, au_note_on, au_drum, au_snd;
    uint8_t au_arp, au_sub, au_drum_type;
    uint32_t au_next, au_sub_ms, au_step_ms, au_note_start, au_note_off, au_drum_start, au_drum_end;
    uint32_t au_rel_end, au_gate_ms;
    float au_freq, au_note_vol, au_last_f, au_last_v, au_glide_from;
    /* echo state */
    bool au_echo_wait, au_echo_on;
    float au_echo_f, au_echo_v;
    uint32_t au_echo_at, au_echo_gap, au_echo_start, au_echo_end;

    uint32_t frame;
    bool alt_latch, back_held, back_used, last_alt;
    int8_t live_key;
    uint32_t press_frame[4], alt_frame, beat_frame, last_beat, toast_until;
    char toast[12];
    bool menu_open, exit_app, editor;
    uint8_t ecur;
    int menu_pos;
    uint8_t sel;
    float scroll;

    FuriMessageQueue* q;
    ViewPort* vp;
    Gui* gui;
    FuriThread* th;
    FuriTimer* timer;
} App;

/* ---------- music theory ---------- */

static void chord_tones(const Settings* s, uint8_t id, int8_t out[4]) {
    const uint8_t* sc = SCALES[s->mode];
    uint8_t d = (id == 7) ? 4 : id;
    for(uint8_t k = 0; k < 3; k++) {
        uint8_t idx = d + 2 * k;
        out[k] = sc[idx % 7] + 12 * (idx / 7);
    }
    if(id == 7) {
        uint8_t idx = d + 6;
        out[3] = sc[idx % 7] + 12 * (idx / 7);
    } else {
        out[3] = out[0] + 12;
    }
}

static void chord_label(const Settings* s, uint8_t id, char* name, size_t nn, char* rom, size_t rn) {
    const uint8_t* sc = SCALES[s->mode];
    uint8_t d = (id == 7) ? 4 : id;
    int8_t t[4];
    chord_tones(s, id, t);
    int third = t[1] - t[0], fifth = t[2] - t[0];
    const char* q = "";
    bool minor = false, dim = false;
    if(third == 3 && fifth == 7) {
        q = "m";
        minor = true;
    } else if(third == 3 && fifth == 6) {
        q = "dim";
        minor = true;
        dim = true;
    } else if(third == 4 && fifth == 8) {
        q = "aug";
    }
    snprintf(name, nn, "%s%s%s", NOTE_NAMES[(s->key + sc[d]) % 12], q, id == 7 ? "7" : "");
    snprintf(rom, rn, "%s", ROMAN[d]);
    if(minor) {
        for(char* p = rom; *p; p++) *p = (char)(*p + 32);
    }
    size_t l = strlen(rom);
    if(dim && l + 1 < rn) {
        rom[l] = 'o';
        rom[l + 1] = 0;
        l++;
    }
    if(id == 7 && l + 1 < rn) {
        rom[l] = '7';
        rom[l + 1] = 0;
    }
}

static uint8_t loop_steps(const App* a) {
    return BARS[a->s.bars] * 16;
}

static float note_freq(int midi) {
    return 440.0f * powf(2.0f, (midi - 69) / 12.0f);
}

static int8_t current_chord(App* a) {
    if(a->live >= 0) return a->live;
    if(a->looper != LoopStop) return a->loop_chord;
    return -1;
}

/* ---------- audio ---------- */

static void toast(App* a, const char* t);

static void spk_start(App* a, float f, float v) {
    if(!a->au_speaker) return;
    if(v < 0.01f) v = 0.01f;
    if(v > 1.0f) v = 1.0f;
    /* avoid needless PWM reconfig while values barely change */
    if(a->au_snd && fabsf(f - a->au_last_f) < 1.0f && fabsf(v - a->au_last_v) < 0.02f) return;
    a->au_snd = true;
    a->au_last_f = f;
    a->au_last_v = v;
    furi_hal_speaker_start(f, v);
}

static void spk_stop(App* a) {
    if(!a->au_speaker || !a->au_snd) return;
    a->au_snd = false;
    furi_hal_speaker_stop();
}

/* piezo only produces square pulses, so "wave" shapes the volume envelope of each note */
static float env_shape(const Patch* p, float t) {
    if(t < 0.0f) t = 0.0f;
    if(t > 1.0f) t = 1.0f;
    switch(p->wave) {
    case 1: return 0.15f + 0.85f * (1.0f - fabsf(2.0f * t - 1.0f));
    case 2: return 1.0f - 0.9f * t;
    case 3: return 0.25f + 0.75f * sinf(PI * t);
    case 4: return expf(-3.5f * t);
    case 5: { /* user shape: linear interpolation between 16 points */
        float x = t * 15.0f;
        uint8_t i = (uint8_t)x;
        float fr = x - i;
        float a = p->uenv[i], b = p->uenv[i < 15 ? i + 1 : 15];
        return (a + (b - a) * fr) / 100.0f;
    }
    default: return 1.0f;
    }
}

/* ADSR amplitude at time t (ms since note start), gate = note length before release */
static float adsr_amp(const Patch* p, uint32_t t, uint32_t gate) {
    if(p->atk > 0 && t < p->atk) return (float)t / (float)p->atk;
    if(t < gate) {
        float sus = p->sus / 100.0f;
        if(p->dec == 0) return sus;
        float x = (float)(t - p->atk) / (float)p->dec;
        if(x > 1.0f) x = 1.0f;
        return 1.0f - (1.0f - sus) * x;
    }
    if(p->rel == 0) return 0.0f;
    uint32_t rt = t - gate;
    if(rt >= p->rel) return 0.0f;
    return (p->sus / 100.0f) * (1.0f - (float)rt / (float)p->rel);
}

static void start_note(App* a, float f, float v, uint32_t len, uint32_t now) {
    a->au_glide_from = a->au_note_on ? a->au_freq : 0.0f;
    a->au_freq = f;
    a->au_note_vol = v;
    a->au_note_on = true;
    a->au_note_start = now;
    a->au_note_off = now + len;
    a->au_rel_end = a->au_note_off + a->s.p.rel;
    a->au_gate_ms = len;
    a->level = v;
    a->au_echo_on = false; /* new note takes the speaker back */
    if(!a->au_drum) {
        float amp = adsr_amp(&a->s.p, 0, len);
        spk_start(a, f, v * amp * env_shape(&a->s.p, 0.0f));
    }
    if(a->s.p.echo > 0) {
        a->au_echo_f = f;
        a->au_echo_v = v * (a->s.p.echo_lvl / 100.0f);
        a->au_echo_gap = a->s.p.echo * a->au_sub_ms;
        if(a->au_echo_gap < 40) a->au_echo_gap = 40;
        a->au_echo_wait = true;
        a->au_echo_at = now + a->au_echo_gap;
    }
}

static void trigger_note(App* a, uint32_t now) {
    int8_t ch = current_chord(a);
    if(ch < 0) return;
    int8_t t[4];
    chord_tones(&a->s, (uint8_t)ch, t);
    if(a->s.inv > 0) { /* inversion: raise lowest tone an octave, re-sort */
        for(uint8_t n = 0; n < a->s.inv; n++) {
            t[0] += 12;
            for(uint8_t x = 0; x < 3; x++)
                for(uint8_t y = x + 1; y < 4; y++)
                    if(t[y] < t[x]) {
                        int8_t tmp = t[x];
                        t[x] = t[y];
                        t[y] = tmp;
                    }
        }
    }
    if(a->s.spread) { /* open voicing: top voices an octave up */
        t[2] += 12;
        t[3] += 12;
    }
    uint8_t k = a->au_arp % 4;
    int semi;
    static const uint8_t alb[4] = {0, 2, 1, 2};
    switch(a->s.arp_pat) {
    case 0:
        semi = t[k];
        break;
    case 1:
        semi = t[3 - k];
        break;
    case 2:
        semi = t[alb[k]];
        break;
    case 3:
        semi = (k == 0 || k == 2) ? t[0] - 12 : (k == 1 ? t[2] : t[1]);
        break;
    default:
        semi = t[rand() % 4];
        break;
    }
    int midi = 60 + a->s.key + ((int)a->s.oct - 2) * 12 + semi;
    if(a->s.arp_oct == 2) midi += 12 * ((a->au_arp / 4) % 2);
    if(midi < 36) midi += 12;
    if(midi > 108) midi = 108;
    float f = note_freq(midi);
    float v = a->s.vol / 10.0f;
    uint32_t len = a->au_sub_ms * GATE_PCT[a->s.gate] / 100;
    if(len < 18) len = 18;
    uint8_t hum = a->s.p.human;
    if(hum > 0) {
        v *= 1.0f - (hum / 150.0f) * ((rand() % 100) / 100.0f);
        len -= (uint32_t)(len * (hum / 200.0f) * ((rand() % 100) / 100.0f));
    }
    start_note(a, f, v, len, now);
    a->au_arp++;
}

static int32_t audio_thread(void* ctx) {
    App* a = ctx;
    a->au_speaker = furi_hal_speaker_acquire(500);
    uint32_t now = furi_get_tick();
    a->au_next = now;
    a->au_sub = 0;
    a->au_sub_ms = 100;
    a->au_step_ms = 100;
    a->gstep = 15;

    while(!a->stop_audio) {
        now = furi_get_tick();
        float v = a->s.vol / 10.0f;

        if(a->resync) {
            a->resync = false;
            a->au_next = now;
            a->au_sub = 0;
            a->au_arp = 0;
            a->gstep = 15;
            a->au_echo_wait = false;
            a->au_echo_on = false;
        }
        if(a->retrig) {
            a->retrig = false;
            a->au_arp = 0;
            trigger_note(a, now);
        }

        if((int32_t)(now - a->au_next) >= 0) {
            if((int32_t)(now - a->au_next) > 120) a->au_next = now;
            bool bass_took = false;
            if(a->au_sub == 0) {
                a->gstep = (a->gstep + 1) % 16;
                uint8_t n = loop_steps(a);
                if(a->looper != LoopStop) {
                    a->lpos = (a->lpos + 1) % n;
                    int8_t e = a->ev[a->lpos];
                    if(e >= 0) a->loop_chord = e;
                }
                float base = 15000.0f / a->s.bpm;
                float sw = a->s.swing * 0.06f;
                a->au_step_ms = (uint32_t)(base * ((a->gstep & 1) ? (1.0f - sw) : (1.0f + sw)));
                a->step_t = now;
                a->step_ms = a->au_step_ms;
                if((a->gstep & 3) == 0) a->beat_count++;
                bool drum_hit = false;
                if(a->s.drums && a->looper != LoopStop) {
                    const uint16_t* dp = DRUM_PATS[a->s.drum_pat];
                    uint16_t bit = 1u << a->gstep;
                    uint8_t type = 0, len = 0;
                    if(dp[0] & bit) {
                        type = 1;
                        len = 30;
                    } else if(dp[1] & bit) {
                        type = 2;
                        len = 22;
                    } else if(dp[2] & bit) {
                        type = 3;
                        len = 8;
                    }
                    if(type) {
                        a->au_drum = true;
                        a->au_drum_type = type;
                        a->au_drum_start = now;
                        a->au_drum_end = now + len;
                        a->level = 1.0f;
                        drum_hit = true;
                    }
                }
                /* bass layer: root an octave down on every beat start */
                int8_t ch = current_chord(a);
                if(!drum_hit && ch >= 0 && a->s.p.bass > 0 && (a->gstep & 3) == 0) {
                    int8_t t[4];
                    chord_tones(&a->s, (uint8_t)ch, t);
                    int midi = 60 + a->s.key + ((int)a->s.oct - 2) * 12 + t[0] - 12;
                    if(midi < 36) midi += 12;
                    float bv = (a->s.p.bass / 10.0f) * v;
                    start_note(a, note_freq(midi), bv, a->au_step_ms * 2, now);
                    a->au_arp++;
                    bass_took = true;
                }
            }
            uint8_t div = a->s.arp_speed + 1;
            a->au_sub_ms = a->au_step_ms / div;
            if(a->au_sub_ms < 15) a->au_sub_ms = 15;
            if(!bass_took) trigger_note(a, now);
            a->au_next += a->au_sub_ms;
            a->au_sub++;
            if(a->au_sub >= div) a->au_sub = 0;
        }

        /* echo scheduling: fires only when the speaker is free, so it fills gaps */
        if(a->au_echo_wait && (int32_t)(now - a->au_echo_at) >= 0) {
            if(a->au_drum || a->au_note_on || a->au_echo_on) {
                a->au_echo_at = now + 15;
            } else if(a->au_echo_v >= 0.04f) {
                a->au_echo_wait = false;
                a->au_echo_on = true;
                a->au_echo_start = now;
                uint32_t d = a->au_echo_gap < 90 ? a->au_echo_gap : 90;
                if(d < 30) d = 30;
                a->au_echo_end = now + d;
            } else {
                a->au_echo_wait = false;
            }
        }
        if(a->au_echo_on) {
            if(now >= a->au_echo_end) {
                a->au_echo_on = false;
                float nv = a->au_echo_v * (a->s.p.echo_lvl / 100.0f);
                if(nv >= 0.04f) {
                    a->au_echo_v = nv;
                    a->au_echo_wait = true;
                    a->au_echo_at = now + a->au_echo_gap;
                }
                if(!a->au_note_on && !a->au_drum) spk_stop(a);
            } else if(!a->au_drum) {
                float t = (float)(now - a->au_echo_start) / (float)(a->au_echo_end - a->au_echo_start);
                float vol = a->au_echo_v * expf(-3.0f * t);
                spk_start(a, a->au_echo_f, vol);
            }
        }

        if(a->au_drum) {
            if((int32_t)(now - a->au_drum_end) >= 0) {
                a->au_drum = false;
                if(!a->au_note_on && !a->au_echo_on) spk_stop(a);
            } else if(!a->au_echo_on) {
                float f;
                float tt = (float)(now - a->au_drum_start) / (float)(a->au_drum_end - a->au_drum_start);
                if(a->au_drum_type == 1) {
                    float kb = 60.0f + (float)a->s.kick_p * 25.0f;
                    f = kb - kb * 0.7f * tt;
                }
                else if(a->au_drum_type == 2)
                    f = 1200.0f + (float)(rand() % 2200);
                else
                    f = 5000.0f + (float)(rand() % 3500);
                spk_start(a, f, a->s.drum_vol / 10.0f);
            }
        }

        if(a->au_note_on) {
            if(now >= a->au_rel_end) {
                a->au_note_on = false;
                if(!a->au_drum && !a->au_echo_on) spk_stop(a);
            } else if(!a->au_drum && !a->au_echo_on) {
                float f = a->au_freq;
                if(a->s.glide > 0 && a->au_glide_from > 0.0f) {
                    uint32_t gt = now - a->au_note_start;
                    if(gt < (uint32_t)a->s.glide) {
                        float gp = (float)gt / (float)a->s.glide;
                        f = a->au_glide_from + (a->au_freq - a->au_glide_from) * gp;
                    }
                }
                float amp = adsr_amp(&a->s.p, now - a->au_note_start, a->au_gate_ms);
                if(a->s.p.vib > 0) {
                    float dt = (now - a->au_note_start) / 1000.0f;
                    f *= 1.0f + (a->s.p.vib / 100.0f) * sinf(2.0f * PI * a->s.p.vibspd * dt);
                }
                uint32_t span = a->au_gate_ms ? a->au_gate_ms : 1;
                float tt = (float)(now - a->au_note_start) / (float)span;
                if(tt > 1.0f) tt = 1.0f;
                float vol = a->au_note_vol * amp * env_shape(&a->s.p, tt);
                spk_start(a, f, vol);
            }
        }
        furi_delay_ms(1);
    }
    if(a->au_speaker) {
        furi_hal_speaker_stop();
        furi_hal_speaker_release();
    }
    return 0;
}

/* ---------- voice files ---------- */

static bool load_voice_file(App* a, uint8_t slot);

static uint8_t clamp_u8(int v, int mn, int mx) {
    if(v < mn) v = mn;
    if(v > mx) v = mx;
    return (uint8_t)v;
}

/* loads a user voice patch from /ext/apps_data/chord_seq/voiceN.txt */
static bool load_voice_file(App* a, uint8_t slot) {
    Storage* st = furi_record_open(RECORD_STORAGE);
    File* f = storage_file_alloc(st);
    char path[96];
    snprintf(path, sizeof(path), SAVE_DIR "/voice%d.txt", slot + 1);
    bool ok = false;
    if(storage_file_open(f, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        char buf[512];
        size_t rd = storage_file_read(f, buf, sizeof(buf) - 1);
        if(rd > 0) {
            buf[rd] = 0;
            Patch p = a->s.p;
            char* sp = NULL;
            for(char* line = strtok_r(buf, "\n\r", &sp); line; line = strtok_r(NULL, "\n\r", &sp)) {
                char* eq = strchr(line, '=');
                if(!eq) continue;
                *eq = 0;
                int val = atoi(eq + 1);
                if(!strcmp(line, "WAVE")) {
                    if(!strcmp(eq + 1, "TRIANGLE")) p.wave = 1;
                    else if(!strcmp(eq + 1, "SAW")) p.wave = 2;
                    else if(!strcmp(eq + 1, "SINE")) p.wave = 3;
                    else if(!strcmp(eq + 1, "DROP")) p.wave = 4;
                    else if(!strcmp(eq + 1, "USER")) p.wave = 5;
                    else p.wave = 0;
                } else if(!strcmp(line, "ATT")) p.atk = clamp_u8(val, 0, 200);
                else if(!strcmp(line, "DEC")) p.dec = (uint16_t)(val < 0 ? 0 : (val > 400 ? 400 : val));
                else if(!strcmp(line, "SUS")) p.sus = clamp_u8(val, 0, 100);
                else if(!strcmp(line, "REL")) p.rel = clamp_u8(val, 0, 800);
                else if(!strcmp(line, "VIB")) p.vib = clamp_u8(val, 0, 15);
                else if(!strcmp(line, "VIBSPD")) p.vibspd = clamp_u8(val, 1, 12);
                else if(!strcmp(line, "ECHO")) p.echo = clamp_u8(val, 0, 6);
                else if(!strcmp(line, "ECHOLVL")) p.echo_lvl = clamp_u8(val, 0, 90);
                else if(!strcmp(line, "BASS")) p.bass = clamp_u8(val, 0, 10);
                else if(!strcmp(line, "HUMAN")) p.human = clamp_u8(val, 0, 100);
                else if(!strcmp(line, "ENV")) { /* user shape: ENV=100,88,76,... */
                    char* sp2 = NULL;
                    uint8_t n = 0;
                    for(char* tok = strtok_r(eq + 1, ",", &sp2); tok && n < 16;
                        tok = strtok_r(NULL, ",", &sp2))
                        p.uenv[n++] = clamp_u8(atoi(tok), 0, 100);
                    while(n < 16) p.uenv[n++] = 0;
                }
                ok = true;
            }
            if(ok) a->s.p = p;
        }
    }
    storage_file_close(f);
    storage_file_free(f);
    furi_record_close(RECORD_STORAGE);
    return ok;
}

static void apply_voice(App* a) {
    if(a->s.voice < N_PRESETS) {
        uint8_t keep[16];
        memcpy(keep, a->s.p.uenv, 16);
        a->s.p = PRESETS[a->s.voice];
        memcpy(a->s.p.uenv, keep, 16);
        toast(a, "Preset");
    } else {
        uint8_t slot = a->s.voice - N_PRESETS;
        if(load_voice_file(a, slot)) {
            toast(a, "Loaded");
        } else {
            toast(a, "No file");
        }
    }
}

/* ---------- save / load ---------- */

static void defaults(App* a) {
    memset(&a->s, 0, sizeof(a->s));
    a->s.oct = 2;
    a->s.gate = 2;
    a->s.vol = 6;
    a->s.arp_speed = 1;
    a->s.arp_oct = 1;
    a->s.drum_vol = 7;
    a->s.kick_p = 2;
    a->s.bpm = 100;
    a->s.bars = 2;
    a->s.voice = 0;
    a->s.p = PRESETS[0];
    static const uint8_t UE[16] = {100, 88, 76, 66, 57, 49, 42, 35, 29, 23, 18, 14, 10, 7, 4, 2};
    memcpy(a->s.p.uenv, UE, 16);
    memset(a->ev, -1, sizeof(a->ev));
}

static void save_all(App* a) {
    Storage* st = furi_record_open(RECORD_STORAGE);
    storage_common_mkdir(st, "/ext/apps_data");
    storage_common_mkdir(st, SAVE_DIR);
    File* f = storage_file_alloc(st);
    if(storage_file_open(f, SAVE_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        SaveData d;
        memset(&d, 0, sizeof(d));
        d.magic = SAVE_MAGIC;
        d.s = a->s;
        memcpy(d.ev, a->ev, MAX_STEPS);
        storage_file_write(f, &d, sizeof(d));
    }
    storage_file_close(f);
    storage_file_free(f);
    furi_record_close(RECORD_STORAGE);
}

static void load_all(App* a) {
    Storage* st = furi_record_open(RECORD_STORAGE);
    File* f = storage_file_alloc(st);
    if(storage_file_open(f, SAVE_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        SaveData d;
        if(storage_file_read(f, &d, sizeof(d)) == sizeof(d) && d.magic == SAVE_MAGIC) {
            Settings* s = &d.s;
            Patch* p = &s->p;
            bool uenv_ok = true;
            for(uint8_t i = 0; i < 16; i++)
                if(p->uenv[i] > 100) uenv_ok = false;
            if(uenv_ok && s->key < 12 && s->mode < 3 && s->oct <= 4 && s->gate <= 3 &&
               s->vol >= 1 && s->vol <= 10 && s->arp_speed <= 3 && s->arp_pat <= 3 &&
               s->bpm >= 60 && s->bpm <= 200 && s->swing <= 5 && s->drums <= 1 &&
               s->drum_pat <= 3 && s->bars <= 2 && s->voice < N_VOICES &&
               s->spread <= 1 && s->inv <= 2 && s->glide <= 200 &&
               s->arp_pat <= 4 && s->arp_oct >= 1 && s->arp_oct <= 2 &&
               s->drum_vol >= 1 && s->drum_vol <= 10 && s->kick_p >= 1 && s->kick_p <= 5 &&
               p->wave <= 5 && p->atk <= 200 && p->dec <= 400 && p->sus <= 100 &&
               p->rel <= 800 && p->vib <= 15 && p->vibspd >= 1 && p->vibspd <= 12 &&
               p->echo <= 6 && p->echo_lvl <= 90 && p->bass <= 10 && p->human <= 100) {
                a->s = d.s;
                for(uint8_t i = 0; i < MAX_STEPS; i++)
                    a->ev[i] = (d.ev[i] >= -1 && d.ev[i] <= 7) ? d.ev[i] : -1;
            }
        }
    }
    storage_file_close(f);
    storage_file_free(f);
    furi_record_close(RECORD_STORAGE);
}

/* ---------- drawing ---------- */

static void draw_play_icon(Canvas* c, int x, int y) {
    for(int i = 0; i < 6; i++) canvas_draw_line(c, x + i, y + i / 2, x + i, y + 6 - i / 2);
}

static void draw_splash(Canvas* c, App* a) {
    uint32_t f = a->frame;
    float p = f / 14.0f;
    if(p > 1.0f) p = 1.0f;
    float e = 1.0f - (1.0f - p) * (1.0f - p) * (1.0f - p);
    int y = -8 + (int)(34.0f * e);
    if(f > 14) y += (int)(3.0f * sinf((f - 14) * 0.9f) * expf(-(float)(f - 14) * 0.15f));
    canvas_set_font(c, FontPrimary);
    canvas_draw_str_aligned(c, 64, y, AlignCenter, AlignCenter, "CHORD SEQ");
    if(f > 16) {
        canvas_set_font(c, FontSecondary);
        canvas_draw_str_aligned(c, 64, 40, AlignCenter, AlignCenter, "HiChord-style looper");
    }
    for(int i = 0; i < 16; i++) {
        float amp = sinf(f * 0.35f + i * 0.8f) * 0.5f + 0.5f;
        int grow = f > 30 ? 30 : (int)f;
        int h = 1 + (int)(amp * 8.0f * grow / 30.0f);
        canvas_draw_box(c, 8 + i * 7, 62 - h, 5, h);
    }
}

static void draw_btn(Canvas* c, App* a, uint8_t dir, int x, int y) {
    bool alt = a->alt_latch ^ a->back_held;
    uint8_t id = KEY_CHORD[alt ? 1 : 0][dir];
    char name[12], rom[8];
    chord_label(&a->s, id, name, sizeof(name), rom, sizeof(rom));
    bool pressed = (a->live_key == (int8_t)dir);
    uint32_t dt = a->frame - a->press_frame[dir];
    int dy = (dt < 2) ? 1 : 0;
    uint32_t at = a->frame - a->alt_frame;
    int xo = 0;
    if(at < 4) xo = (int)(4 - at) * ((dir & 1) ? 1 : -1);
    if(pressed) {
        canvas_draw_rbox(c, x, y + dy, 34, 12, 3);
        canvas_set_color(c, ColorWhite);
        canvas_draw_str_aligned(c, x + 17 + xo, y + 6 + dy, AlignCenter, AlignCenter, name);
        canvas_set_color(c, ColorBlack);
    } else {
        canvas_draw_rframe(c, x, y, 34, 12, 3);
        canvas_draw_str_aligned(c, x + 17 + xo, y + 6, AlignCenter, AlignCenter, name);
    }
}

static void draw_main(Canvas* c, App* a) {
    char b[24];
    canvas_set_font(c, FontSecondary);
    snprintf(b, sizeof(b), "%s %s", NOTE_NAMES[a->s.key], MODE_SHORT[a->s.mode]);
    canvas_draw_str(c, 2, 8, b);
    bool alt = a->alt_latch ^ a->back_held;
    if(alt) {
        canvas_draw_rbox(c, 50, 0, 22, 10, 2);
        canvas_set_color(c, ColorWhite);
        canvas_draw_str(c, 53, 8, "ALT");
        canvas_set_color(c, ColorBlack);
    }
    snprintf(b, sizeof(b), "%dbpm", a->s.bpm);
    canvas_draw_str(c, 77, 8, b);
    uint32_t bt = a->frame - a->beat_frame;
    if(a->looper == LoopRec) {
        if((a->frame / 8) % 2 == 0) canvas_draw_disc(c, 121, 5, 4);
        else canvas_draw_circle(c, 121, 5, 4);
    } else if(a->looper == LoopPlay) {
        draw_play_icon(c, 118 - (bt < 3 ? 1 : 0), 2);
    } else {
        canvas_draw_frame(c, 118, 2, 6, 6);
    }
    canvas_draw_line(c, 0, 10, 127, 10);

    draw_btn(c, a, 0, 47, 12);
    draw_btn(c, a, 3, 10, 26);
    draw_btn(c, a, 1, 84, 26);
    draw_btn(c, a, 2, 47, 40);

    int8_t cur = a->live >= 0 ? a->live : (a->looper != LoopStop ? a->loop_chord : -1);
    if(cur >= 0) {
        char name[12], rom[8];
        chord_label(&a->s, (uint8_t)cur, name, sizeof(name), rom, sizeof(rom));
        canvas_set_font(c, FontPrimary);
        canvas_draw_str_aligned(c, 64, 32, AlignCenter, AlignCenter, rom);
        canvas_set_font(c, FontSecondary);
    } else {
        float amp = 1.0f + a->level * 5.0f;
        for(int px = 0; px < 24; px++) {
            int y = 32 + (int)(amp * sinf((px + a->frame * 2) * 0.45f));
            canvas_draw_dot(c, 52 + px, y);
        }
    }

    for(int side = 0; side < 2; side++) {
        int x0 = side ? 120 : 2;
        for(int i = 0; i < 3; i++) {
            float m = 0.35f + 0.65f * fabsf(sinf(a->frame * 0.35f + i * 1.9f + side * 1.1f));
            int h = 1 + (int)(a->level * 34.0f * m);
            canvas_draw_box(c, x0 + i * 3, 52 - h, 2, h);
        }
    }

    uint8_t n = loop_steps(a);
    uint8_t cur_bar = a->lpos / 16;
    uint8_t ph = a->gstep;
    const uint16_t* dp = DRUM_PATS[a->s.drum_pat];
    for(int i = 0; i < 16; i++) {
        int x = 4 + i * 7;
        canvas_draw_frame(c, x, 55, 5, 7);
        if(a->s.drums) {
            uint16_t bit = 1u << i;
            int h = (dp[0] & bit) ? 5 : ((dp[1] & bit) ? 3 : ((dp[2] & bit) ? 1 : 0));
            if(h) canvas_draw_box(c, x + 1, 61 - h, 3, h);
        }
        if(a->ev[cur_bar * 16 + i] >= 0) canvas_draw_dot(c, x + 2, 53);
        if(a->looper != LoopStop && i == ph) canvas_draw_rframe(c, x - 1, 54, 7, 9, 1);
    }
    if(n > 16) {
        for(int bar = 0; bar < n / 16; bar++) {
            int bx = 4 + bar * (112 / (n / 16));
            canvas_draw_line(c, bx, 63, bx + 112 / (n / 16) - 3, 63);
            if(bar == cur_bar) canvas_draw_line(c, bx, 62, bx + 112 / (n / 16) - 3, 62);
        }
    }

    if(a->frame < a->toast_until) {
        int w = canvas_string_width(c, a->toast) + 10;
        canvas_set_color(c, ColorWhite);
        canvas_draw_box(c, 64 - w / 2 - 1, 22, w + 2, 14);
        canvas_set_color(c, ColorBlack);
        canvas_draw_rbox(c, 64 - w / 2, 23, w, 12, 3);
        canvas_set_color(c, ColorWhite);
        canvas_draw_str_aligned(c, 64, 29, AlignCenter, AlignCenter, a->toast);
        canvas_set_color(c, ColorBlack);
    }
}

static void item_value(const Settings* s, uint8_t i, char* b, size_t n) {
    switch(i) {
    case IT_KEY: snprintf(b, n, "%s", NOTE_NAMES[s->key]); break;
    case IT_MODE: snprintf(b, n, "%s", MODE_NAMES[s->mode]); break;
    case IT_VOICE: snprintf(b, n, "%s", VOICE_NAMES[s->voice]); break;
    case IT_WAVE: snprintf(b, n, "%s", WAVE_NAMES[s->p.wave]); break;
    case IT_WAVEED: snprintf(b, n, "EDIT"); break;
    case IT_OCT: snprintf(b, n, "%+d", (int)s->oct - 2); break;
    case IT_GATE: snprintf(b, n, "%d%%", GATE_PCT[s->gate]); break;
    case IT_VOL: snprintf(b, n, "%d", s->vol); break;
    case IT_ATK: snprintf(b, n, "%dms", s->p.atk); break;
    case IT_DEC: snprintf(b, n, "%dms", s->p.dec); break;
    case IT_SUS: snprintf(b, n, "%d%%", s->p.sus); break;
    case IT_REL: snprintf(b, n, "%dms", s->p.rel); break;
    case IT_VIB: snprintf(b, n, "%d%%", s->p.vib); break;
    case IT_VIBSPD: snprintf(b, n, "%dHz", s->p.vibspd); break;
    case IT_ECHO: snprintf(b, n, "%d", s->p.echo); break;
    case IT_ECHOLVL: snprintf(b, n, "%d%%", s->p.echo_lvl); break;
    case IT_BASS: snprintf(b, n, "%d", s->p.bass); break;
    case IT_HUMAN: snprintf(b, n, "%d%%", s->p.human); break;
    case IT_ARPSPD: snprintf(b, n, "x%d", s->arp_speed + 1); break;
    case IT_ARPPAT: snprintf(b, n, "%s", PAT_NAMES[s->arp_pat]); break;
    case IT_ARPOCT: snprintf(b, n, "%d", s->arp_oct); break;
    case IT_BPM: snprintf(b, n, "%d", s->bpm); break;
    case IT_SWING: snprintf(b, n, "%d%%", s->swing * 6); break;
    case IT_DRUMS: snprintf(b, n, "%s", s->drums ? "ON" : "OFF"); break;
    case IT_DRUMPAT: snprintf(b, n, "%s", DRUMPAT_NAMES[s->drum_pat]); break;
    case IT_DRUMVOL: snprintf(b, n, "%d", s->drum_vol); break;
    case IT_KICKP: snprintf(b, n, "%d", s->kick_p); break;
    case IT_SPREAD: snprintf(b, n, "%s", s->spread ? "Wide" : "Normal"); break;
    case IT_INV: snprintf(b, n, "%s", INV_NAMES[s->inv]); break;
    case IT_GLIDE: snprintf(b, n, "%dms", s->glide); break;
    case IT_BARS: snprintf(b, n, "%d", BARS[s->bars]); break;
    default: snprintf(b, n, "OK"); break;
    }
}

static void draw_menu(Canvas* c, App* a) {
    float p = a->menu_pos / 100.0f;
    float e = 1.0f - (1.0f - p) * (1.0f - p);
    int x0 = 128 - (int)(128.0f * e);
    canvas_set_color(c, ColorWhite);
    canvas_draw_box(c, x0, 0, 128, 64);
    canvas_set_color(c, ColorBlack);
    canvas_draw_line(c, x0, 0, x0, 63);
    canvas_set_font(c, FontSecondary);
    for(int i = 0; i < N_ITEMS; i++) {
        int y = 13 + (int)((i - a->scroll) * 12.0f);
        if(y < 8 || y > 63) continue;
        char val[16];
        item_value(&a->s, i, val, sizeof(val));
        bool sel = (i == a->sel);
        if(sel) {
            canvas_draw_rbox(c, x0 + 2, y, 118, 11, 2);
            canvas_set_color(c, ColorWhite);
        }
        canvas_draw_str(c, x0 + 6, y + 8, ITEM_NAMES[i]);
        canvas_draw_str_aligned(c, x0 + 108, y + 6, AlignRight, AlignCenter, val);
        if(sel && i != IT_CLEAR && i != IT_RESET) {
            int nudge = (a->frame / 6) % 2;
            int vw = canvas_string_width(c, val);
            canvas_draw_str(c, x0 + 108 - vw - 8 - nudge, y + 8, "<");
            canvas_draw_str(c, x0 + 112 + nudge, y + 8, ">");
        }
        canvas_set_color(c, ColorBlack);
    }
    canvas_draw_box(c, x0, 0, 128, 11);
    canvas_set_color(c, ColorWhite);
    canvas_set_font(c, FontPrimary);
    canvas_draw_str(c, x0 + 4, 9, "SETTINGS");
    char pg[10];
    snprintf(pg, sizeof(pg), "%d/%d", a->sel + 1, N_ITEMS);
    canvas_set_font(c, FontSecondary);
    canvas_draw_str_aligned(c, x0 + 123, 6, AlignRight, AlignCenter, pg);
    canvas_set_color(c, ColorBlack);
    int th = 48 * 4 / N_ITEMS;
    int ty = 14 + (int)((48 - th) * a->scroll / (N_ITEMS - 4));
    for(int y = 14; y < 62; y += 3) canvas_draw_dot(c, x0 + 125, y);
    canvas_draw_box(c, x0 + 124, ty, 3, th);
}

static void draw_editor(Canvas* c, App* a) {
    canvas_set_font(c, FontPrimary);
    canvas_draw_str(c, 4, 9, "WAVE EDIT");
    canvas_set_font(c, FontSecondary);
    char b[14];
    snprintf(b, sizeof(b), "pt %d = %d", a->ecur + 1, a->s.p.uenv[a->ecur]);
    canvas_draw_str_aligned(c, 124, 7, AlignRight, AlignCenter, b);
    canvas_draw_line(c, 0, 11, 127, 11);
    for(uint8_t i = 0; i < 16; i++) {
        int x = 2 + i * 8;
        int h = 1 + (a->s.p.uenv[i] * 44) / 100;
        if(i == a->ecur) {
            canvas_draw_rbox(c, x, 58 - h, 6, h, 1);
        } else {
            canvas_draw_box(c, x + 1, 58 - h, 4, h);
        }
    }
    canvas_draw_line(c, 0, 59, 127, 59);
    canvas_draw_str(c, 0, 63, "up/dn=amp lr=pt OK=done");
}

static void draw_cb(Canvas* c, void* ctx) {
    App* a = ctx;
    canvas_clear(c);
    canvas_set_color(c, ColorBlack);
    if(a->frame < SPLASH_FRAMES) {
        draw_splash(c, a);
        return;
    }
    if(a->editor) {
        draw_editor(c, a);
        return;
    }
    if(a->menu_pos < 100) draw_main(c, a);
    if(a->menu_pos > 0) draw_menu(c, a);
}

/* ---------- input ---------- */

static void input_cb(InputEvent* e, void* ctx) {
    App* a = ctx;
    furi_message_queue_put(a->q, e, 0);
}

static void toast(App* a, const char* t) {
    snprintf(a->toast, sizeof(a->toast), "%s", t);
    a->toast_until = a->frame + 28;
}

static bool loop_has_events(const App* a) {
    for(uint8_t i = 0; i < MAX_STEPS; i++)
        if(a->ev[i] >= 0) return true;
    return false;
}

static void loop_toggle(App* a) {
    if(a->looper == LoopStop) {
        a->loop_chord = -1;
        a->lpos = loop_steps(a) - 1;
        a->resync = true;
        if(loop_has_events(a)) {
            a->looper = LoopPlay;
            toast(a, "PLAY");
        } else {
            a->looper = LoopRec;
            toast(a, "REC");
        }
    } else if(a->looper == LoopRec) {
        a->looper = LoopPlay;
        toast(a, "PLAY");
        save_all(a);
    } else {
        a->looper = LoopStop;
        a->loop_chord = -1;
        toast(a, "STOP");
    }
}

static void reset_settings(App* a) {
    int8_t ev[MAX_STEPS];
    memcpy(ev, a->ev, MAX_STEPS);
    defaults(a);
    memcpy(a->ev, ev, MAX_STEPS);
    a->lpos = a->lpos % loop_steps(a);
    save_all(a);
}

static void press_chord(App* a, uint8_t dir, int8_t id) {
    a->live = id;
    a->live_key = dir;
    a->press_frame[dir] = a->frame;
    a->retrig = true;
    if(a->looper == LoopRec) {
        uint8_t n = loop_steps(a);
        uint8_t p = a->lpos;
        if(furi_get_tick() - a->step_t > a->step_ms / 2) p = (p + 1) % n;
        a->ev[p] = id;
    }
}

static void change_item(App* a, uint8_t i, int d) {
    Settings* s = &a->s;
    if(i == IT_VOICE) {
        int v = (int)s->voice + d;
        if(v < 0) v = N_VOICES - 1;
        if(v >= N_VOICES) v = 0;
        s->voice = (uint8_t)v;
        apply_voice(a);
        return;
    }
    uint8_t* p = NULL;
    uint16_t* p16 = NULL;
    int mn = 0, mx = 1, st = 1;
    switch(i) {
    case IT_KEY: p = &s->key; mx = 11; break;
    case IT_MODE: p = &s->mode; mx = 2; break;
    case IT_WAVE: p = &s->p.wave; mx = 5; break;
    case IT_OCT: p = &s->oct; mx = 4; break;
    case IT_GATE: p = &s->gate; mx = 3; break;
    case IT_VOL: p = &s->vol; mn = 1; mx = 10; break;
    case IT_ATK: p = &s->p.atk; mx = 200; st = 5; break;
    case IT_DEC: p16 = &s->p.dec; mx = 400; st = 10; break;
    case IT_SUS: p = &s->p.sus; mx = 100; st = 10; break;
    case IT_REL: p16 = &s->p.rel; mx = 800; st = 20; break;
    case IT_VIB: p = &s->p.vib; mx = 15; break;
    case IT_VIBSPD: p = &s->p.vibspd; mn = 1; mx = 12; break;
    case IT_ECHO: p = &s->p.echo; mx = 6; break;
    case IT_ECHOLVL: p = &s->p.echo_lvl; mx = 90; st = 10; break;
    case IT_BASS: p = &s->p.bass; mx = 10; break;
    case IT_HUMAN: p = &s->p.human; mx = 100; st = 10; break;
    case IT_ARPSPD: p = &s->arp_speed; mx = 3; break;
    case IT_ARPPAT: p = &s->arp_pat; mx = 4; break;
    case IT_ARPOCT: p = &s->arp_oct; mn = 1; mx = 2; break;
    case IT_BPM: p = &s->bpm; mn = 60; mx = 200; st = 5; break;
    case IT_SWING: p = &s->swing; mx = 5; break;
    case IT_DRUMS: p = &s->drums; mx = 1; break;
    case IT_DRUMPAT: p = &s->drum_pat; mx = 3; break;
    case IT_DRUMVOL: p = &s->drum_vol; mn = 1; mx = 10; break;
    case IT_KICKP: p = &s->kick_p; mn = 1; mx = 5; break;
    case IT_SPREAD: p = &s->spread; mx = 1; break;
    case IT_INV: p = &s->inv; mx = 2; break;
    case IT_GLIDE: p = &s->glide; mn = 0; mx = 200; st = 20; break;
    case IT_BARS: p = &s->bars; mx = 2; break;
    default: return;
    }
    int v = (int)(p16 ? *p16 : *p) + d * st;
    if(v > mx) v = mn;
    if(v < mn) v = mx;
    if(p16) *p16 = (uint16_t)v;
    else *p = (uint8_t)v;
    if(i == IT_BARS) {
        a->lpos = a->lpos % loop_steps(a);
    }
}

static void close_menu(App* a) {
    a->menu_open = false;
    save_all(a);
    toast(a, "Saved");
}

static void handle_editor(App* a, InputEvent* e) {
    bool rep = (e->type == InputTypePress || e->type == InputTypeRepeat);
    uint8_t* u = a->s.p.uenv;
    if(rep && e->key == InputKeyLeft && a->ecur > 0) a->ecur--;
    else if(rep && e->key == InputKeyRight && a->ecur < 15) a->ecur++;
    else if(rep && e->key == InputKeyUp) u[a->ecur] = clamp_u8(u[a->ecur] + 10, 0, 100);
    else if(rep && e->key == InputKeyDown) u[a->ecur] = clamp_u8(u[a->ecur] - 10, 0, 100);
    else if(e->type == InputTypeShort && (e->key == InputKeyOk || e->key == InputKeyBack)) {
        a->editor = false;
        save_all(a);
        a->menu_open = true;
        toast(a, "Saved");
    }
}

static void handle_menu(App* a, InputEvent* e) {
    bool rep = (e->type == InputTypePress || e->type == InputTypeRepeat);
    if(rep && e->key == InputKeyUp) a->sel = (a->sel + N_ITEMS - 1) % N_ITEMS;
    else if(rep && e->key == InputKeyDown) a->sel = (a->sel + 1) % N_ITEMS;
    else if(rep && e->key == InputKeyLeft) change_item(a, a->sel, -1);
    else if(rep && e->key == InputKeyRight) change_item(a, a->sel, 1);
    else if(e->type == InputTypeShort && e->key == InputKeyOk) {
        if(a->sel == IT_CLEAR) {
            memset(a->ev, -1, MAX_STEPS);
            a->loop_chord = -1;
            a->looper = LoopStop;
            toast(a, "Cleared");
        } else if(a->sel == IT_RESET) {
            reset_settings(a);
            toast(a, "Reset");
        } else if(a->sel == IT_VOICE) {
            apply_voice(a);
        } else if(a->sel == IT_WAVEED) {
            a->s.p.wave = 5; /* switch to the user shape */
            a->editor = true;
            a->menu_open = false;
            a->menu_pos = 0;
        } else {
            close_menu(a);
        }
    } else if(e->type == InputTypeShort && e->key == InputKeyBack) {
        close_menu(a);
    }
}

static void handle_main(App* a, InputEvent* e) {
    int dir = -1;
    if(e->key == InputKeyUp) dir = 0;
    else if(e->key == InputKeyRight) dir = 1;
    else if(e->key == InputKeyDown) dir = 2;
    else if(e->key == InputKeyLeft) dir = 3;

    if(dir >= 0) {
        if(e->type == InputTypePress) {
            bool alt = a->alt_latch ^ a->back_held;
            if(a->back_held) a->back_used = true;
            press_chord(a, (uint8_t)dir, KEY_CHORD[alt ? 1 : 0][dir]);
        } else if(e->type == InputTypeRelease) {
            if(a->live_key == dir) {
                a->live = -1;
                a->live_key = -1;
            }
        }
    } else if(e->key == InputKeyOk) {
        if(e->type == InputTypeShort) {
            loop_toggle(a);
        } else if(e->type == InputTypeLong) {
            a->live = -1;
            a->live_key = -1;
            a->menu_open = true;
            /* re-read user voice file so edits from SD appear right away */
            if(a->s.voice >= N_PRESETS) load_voice_file(a, a->s.voice - N_PRESETS);
        }
    } else if(e->key == InputKeyBack) {
        if(e->type == InputTypePress) {
            a->back_held = true;
            a->back_used = false;
        } else if(e->type == InputTypeRelease) {
            a->back_held = false;
        } else if(e->type == InputTypeShort) {
            if(!a->back_used) a->alt_latch = !a->alt_latch;
        } else if(e->type == InputTypeLong) {
            if(!a->back_used) a->exit_app = true;
        }
    }
}

/* ---------- ui timer ---------- */

static void timer_cb(void* ctx) {
    App* a = ctx;
    a->frame++;
    if(a->menu_open && a->menu_pos < 100) {
        a->menu_pos += 16;
        if(a->menu_pos > 100) a->menu_pos = 100;
    } else if(!a->menu_open && a->menu_pos > 0) {
        a->menu_pos -= 20;
        if(a->menu_pos < 0) a->menu_pos = 0;
    }
    float target = (float)a->sel - 1.0f;
    if(target < 0) target = 0;
    if(target > N_ITEMS - 4) target = N_ITEMS - 4;
    a->scroll += (target - a->scroll) * 0.4f;
    a->level *= 0.82f;
    bool alt = a->alt_latch ^ a->back_held;
    if(alt != a->last_alt) {
        a->last_alt = alt;
        a->alt_frame = a->frame;
    }
    if(a->beat_count != a->last_beat) {
        a->last_beat = a->beat_count;
        a->beat_frame = a->frame;
    }
    view_port_update(a->vp);
}

int32_t chord_seq_app(void* p) {
    UNUSED(p);
    App* a = malloc(sizeof(App));
    memset(a, 0, sizeof(App));
    defaults(a);
    load_all(a);
    a->live = -1;
    a->live_key = -1;
    a->loop_chord = -1;

    a->q = furi_message_queue_alloc(16, sizeof(InputEvent));
    a->vp = view_port_alloc();
    view_port_draw_callback_set(a->vp, draw_cb, a);
    view_port_input_callback_set(a->vp, input_cb, a);
    a->gui = furi_record_open(RECORD_GUI);
    gui_add_view_port(a->gui, a->vp, GuiLayerFullscreen);

    a->th = furi_thread_alloc_ex("ChordAudio", 2048, audio_thread, a);
    furi_thread_start(a->th);
    a->timer = furi_timer_alloc(timer_cb, FuriTimerTypePeriodic, a);
    furi_timer_start(a->timer, furi_ms_to_ticks(33));

    InputEvent e;
    while(!a->exit_app) {
        if(furi_message_queue_get(a->q, &e, 50) != FuriStatusOk) continue;
        if(a->editor) handle_editor(a, &e);
        else if(a->menu_open) handle_menu(a, &e);
        else handle_main(a, &e);
    }

    save_all(a);
    furi_timer_stop(a->timer);
    furi_timer_free(a->timer);
    a->stop_audio = true;
    furi_thread_join(a->th);
    furi_thread_free(a->th);
    gui_remove_view_port(a->gui, a->vp);
    furi_record_close(RECORD_GUI);
    view_port_free(a->vp);
    furi_message_queue_free(a->q);
    free(a);
    return 0;
}

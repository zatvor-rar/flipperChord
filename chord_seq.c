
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
#define SAVE_MAGIC 0xC4D50003UL
#define MAX_STEPS 64
#define N_ITEMS 13
#define SPLASH_FRAMES 48

static const char* NOTE_NAMES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char* MODE_NAMES[3] = {"Major", "Minor", "Dorian"};
static const char* MODE_SHORT[3] = {"Maj", "Min", "Dor"};
static const char* WAVE_NAMES[3] = {"Square", "Triangle", "Saw"};
static const char* PAT_NAMES[4] = {"Up", "Down", "Alberti", "Boom-chick"};
static const char* ROMAN[7] = {"I", "II", "III", "IV", "V", "VI", "VII"};
static const char* ITEM_NAMES[N_ITEMS] = {
    "Key", "Mode", "Wave", "Octave", "Gate", "Volume", "Arp speed",
    "Arp pattern", "Tempo", "Swing", "Drums", "Loop bars", "Clear loop"};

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

#define DRUM_KICK 0x0501
#define DRUM_SNARE 0x1010
#define DRUM_HAT 0x4444

typedef struct {
    uint8_t key, mode, wave, oct, gate, vol, arp_speed, arp_pat, bpm, swing, drums, bars;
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

    bool au_speaker, au_note_on, au_drum;
    uint8_t au_arp, au_sub, au_drum_type;
    uint32_t au_next, au_sub_ms, au_step_ms, au_note_start, au_note_off, au_drum_start, au_drum_end;
    float au_freq;

    uint32_t frame;
    bool alt_latch, back_held, back_used, last_alt;
    int8_t live_key;
    uint32_t press_frame[4], alt_frame, beat_frame, last_beat, toast_until;
    char toast[12];
    bool menu_open, exit_app;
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

/* ---------- audio ---------- */

static void spk_start(App* a, float f, float v) {
    if(!a->au_speaker) return;
    if(v < 0.01f) v = 0.01f;
    if(v > 1.0f) v = 1.0f;
    furi_hal_speaker_start(f, v);
}

static void spk_stop(App* a) {
    if(a->au_speaker) furi_hal_speaker_stop();
}

/* piezo only produces square pulses, so "wave" shapes the volume envelope of each note */
static float env_shape(uint8_t wave, float t) {
    if(wave == 1) return 0.15f + 0.85f * (1.0f - fabsf(2.0f * t - 1.0f));
    if(wave == 2) return 1.0f - 0.9f * t;
    return 1.0f;
}

static void trigger_note(App* a, uint32_t now) {
    int8_t ch = a->live >= 0 ? a->live : (a->looper != LoopStop ? a->loop_chord : -1);
    if(ch < 0) return;
    int8_t t[4];
    chord_tones(&a->s, (uint8_t)ch, t);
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
    default:
        semi = (k == 0 || k == 2) ? t[0] - 12 : (k == 1 ? t[2] : t[1]);
        break;
    }
    int midi = 60 + a->s.key + ((int)a->s.oct - 2) * 12 + semi;
    if(midi < 36) midi += 12;
    if(midi > 108) midi = 108;
    a->au_freq = note_freq(midi);
    a->au_note_on = true;
    a->au_note_start = now;
    uint32_t len = a->au_sub_ms * GATE_PCT[a->s.gate] / 100;
    if(len < 18) len = 18;
    a->au_note_off = now + len;
    a->level = a->s.vol / 10.0f;
    if(!a->au_drum) spk_start(a, a->au_freq, (a->s.vol / 10.0f) * env_shape(a->s.wave, 0.0f));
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
        }
        if(a->retrig) {
            a->retrig = false;
            a->au_arp = 0;
            trigger_note(a, now);
        }

        if((int32_t)(now - a->au_next) >= 0) {
            if((int32_t)(now - a->au_next) > 120) a->au_next = now;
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
                if(a->s.drums && a->looper != LoopStop) {
                    uint16_t bit = 1u << a->gstep;
                    uint8_t type = 0, len = 0;
                    if(DRUM_KICK & bit) {
                        type = 1;
                        len = 30;
                    } else if(DRUM_SNARE & bit) {
                        type = 2;
                        len = 22;
                    } else if(DRUM_HAT & bit) {
                        type = 3;
                        len = 8;
                    }
                    if(type) {
                        a->au_drum = true;
                        a->au_drum_type = type;
                        a->au_drum_start = now;
                        a->au_drum_end = now + len;
                        a->level = 1.0f;
                    }
                }
            }
            uint8_t div = a->s.arp_speed + 1;
            a->au_sub_ms = a->au_step_ms / div;
            if(a->au_sub_ms < 15) a->au_sub_ms = 15;
            trigger_note(a, now);
            a->au_next += a->au_sub_ms;
            a->au_sub++;
            if(a->au_sub >= div) a->au_sub = 0;
        }

        if(a->au_drum) {
            if((int32_t)(now - a->au_drum_end) >= 0) {
                a->au_drum = false;
                if(a->au_note_on && (int32_t)(now - a->au_note_off) < 0)
                    spk_start(a, a->au_freq, v);
                else
                    spk_stop(a);
            } else {
                float f;
                float tt = (float)(now - a->au_drum_start) / (float)(a->au_drum_end - a->au_drum_start);
                if(a->au_drum_type == 1)
                    f = 170.0f - 120.0f * tt;
                else if(a->au_drum_type == 2)
                    f = 1200.0f + (float)(rand() % 2200);
                else
                    f = 5000.0f + (float)(rand() % 3500);
                spk_start(a, f, v);
            }
        }

        if(a->au_note_on) {
            if((int32_t)(now - a->au_note_off) >= 0) {
                a->au_note_on = false;
                if(!a->au_drum) spk_stop(a);
            } else if(!a->au_drum && a->s.wave != 0 && a->au_speaker) {
                float tt = (float)(now - a->au_note_start) / (float)(a->au_note_off - a->au_note_start);
                float vv = v * env_shape(a->s.wave, tt);
                if(vv < 0.01f) vv = 0.01f;
                furi_hal_speaker_set_volume(vv);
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

/* ---------- save / load ---------- */

static void defaults(App* a) {
    Settings d = {0, 0, 0, 2, 2, 6, 1, 0, 100, 0, 0, 2};
    a->s = d;
    memset(a->ev, -1, MAX_STEPS);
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
            if(s->key < 12 && s->mode < 3 && s->wave < 3 && s->oct <= 4 && s->gate <= 3 &&
               s->vol >= 1 && s->vol <= 10 && s->arp_speed <= 3 && s->arp_pat <= 3 &&
               s->bpm >= 60 && s->bpm <= 200 && s->swing <= 5 && s->drums <= 1 && s->bars <= 2) {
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
    for(int i = 0; i < 16; i++) {
        int x = 4 + i * 7;
        canvas_draw_frame(c, x, 55, 5, 7);
        if(a->s.drums) {
            uint16_t bit = 1u << i;
            int h = (DRUM_KICK & bit) ? 5 : ((DRUM_SNARE & bit) ? 3 : ((DRUM_HAT & bit) ? 1 : 0));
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
    case 0: snprintf(b, n, "%s", NOTE_NAMES[s->key]); break;
    case 1: snprintf(b, n, "%s", MODE_NAMES[s->mode]); break;
    case 2: snprintf(b, n, "%s", WAVE_NAMES[s->wave]); break;
    case 3: snprintf(b, n, "%+d", (int)s->oct - 2); break;
    case 4: snprintf(b, n, "%d%%", GATE_PCT[s->gate]); break;
    case 5: snprintf(b, n, "%d", s->vol); break;
    case 6: snprintf(b, n, "x%d", s->arp_speed + 1); break;
    case 7: snprintf(b, n, "%s", PAT_NAMES[s->arp_pat]); break;
    case 8: snprintf(b, n, "%d", s->bpm); break;
    case 9: snprintf(b, n, "%d%%", s->swing * 6); break;
    case 10: snprintf(b, n, "%s", s->drums ? "ON" : "OFF"); break;
    case 11: snprintf(b, n, "%d", BARS[s->bars]); break;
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
        if(sel && i != 12) {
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

static void draw_cb(Canvas* c, void* ctx) {
    App* a = ctx;
    canvas_clear(c);
    canvas_set_color(c, ColorBlack);
    if(a->frame < SPLASH_FRAMES) {
        draw_splash(c, a);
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
    uint8_t* p;
    int mn = 0, mx = 1, st = 1;
    switch(i) {
    case 0: p = &s->key; mx = 11; break;
    case 1: p = &s->mode; mx = 2; break;
    case 2: p = &s->wave; mx = 2; break;
    case 3: p = &s->oct; mx = 4; break;
    case 4: p = &s->gate; mx = 3; break;
    case 5: p = &s->vol; mn = 1; mx = 10; break;
    case 6: p = &s->arp_speed; mx = 3; break;
    case 7: p = &s->arp_pat; mx = 3; break;
    case 8: p = &s->bpm; mn = 60; mx = 200; st = 5; break;
    case 9: p = &s->swing; mx = 5; break;
    case 10: p = &s->drums; mx = 1; break;
    case 11: p = &s->bars; mx = 2; break;
    default: return;
    }
    int v = (int)*p + d * st;
    if(v > mx) v = mn;
    if(v < mn) v = mx;
    *p = (uint8_t)v;
    if(i == 11) {
        a->lpos = a->lpos % loop_steps(a);
    }
}

static void close_menu(App* a) {
    a->menu_open = false;
    save_all(a);
    toast(a, "Saved");
}

static void handle_menu(App* a, InputEvent* e) {
    bool rep = (e->type == InputTypePress || e->type == InputTypeRepeat);
    if(rep && e->key == InputKeyUp) a->sel = (a->sel + N_ITEMS - 1) % N_ITEMS;
    else if(rep && e->key == InputKeyDown) a->sel = (a->sel + 1) % N_ITEMS;
    else if(rep && e->key == InputKeyLeft) change_item(a, a->sel, -1);
    else if(rep && e->key == InputKeyRight) change_item(a, a->sel, 1);
    else if(e->type == InputTypeShort && e->key == InputKeyOk) {
        if(a->sel == 12) {
            memset(a->ev, -1, MAX_STEPS);
            a->loop_chord = -1;
            a->looper = LoopStop;
            toast(a, "Cleared");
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
        if(a->menu_open) handle_menu(a, &e);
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

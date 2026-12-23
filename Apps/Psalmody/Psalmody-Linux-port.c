#include <gtk/gtk.h>
#include <SDL2/SDL.h>
#include <alsa/asoundlib.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

// =========================================================================
// 1. ESTRUTURAS DO PSALMODY (Ordem exata do PsalmodyMain.HC + ABNT2)
// =========================================================================

#define PSM_KEYS_NUM 20
#define PSM_W_W 34
#define PSM_W_H 95
#define PSM_B_W 20
#define PSM_B_H 58

#define KBD_X 20
#define KBD_Y 125

#define MAX_NOTES 512

typedef struct {
    int x, w, h;
    bool is_black;
    int semitone_offset; // Offset a partir de C (0 = C, -8 = E da oitava anterior)
    const char *note_name;
    guint keyval;
    char key_label[16];
} PsmKey;

static PsmKey psm_kbd[PSM_KEYS_NUM] = {
    // Teclas pretas (checar primeiro no clique)
    { 2 * PSM_W_W - PSM_B_W / 2, PSM_B_W, PSM_B_H, true,  -6, "F#", GDK_KEY_e,           "e" },
    { 3 * PSM_W_W - PSM_B_W / 2, PSM_B_W, PSM_B_H, true,  -4, "G#", GDK_KEY_r,           "r" },
    { 4 * PSM_W_W - PSM_B_W / 2, PSM_B_W, PSM_B_H, true,  -2, "A#", GDK_KEY_t,           "t" },
    { 6 * PSM_W_W - PSM_B_W / 2, PSM_B_W, PSM_B_H, true,   1, "C#", GDK_KEY_u,           "u" },
    { 7 * PSM_W_W - PSM_B_W / 2, PSM_B_W, PSM_B_H, true,   3, "D#", GDK_KEY_i,           "i" },
    { 9 * PSM_W_W - PSM_B_W / 2, PSM_B_W, PSM_B_H, true,   6, "F#", GDK_KEY_p,           "p" },
    {10 * PSM_W_W - PSM_B_W / 2, PSM_B_W, PSM_B_H, true,   8, "G#", GDK_KEY_acute,       "´" },
    {11 * PSM_W_W - PSM_B_W / 2, PSM_B_W, PSM_B_H, true,  10, "A#", GDK_KEY_bracketleft, "[" },

    // Teclas brancas
    { 0 * PSM_W_W, PSM_W_W, PSM_W_H, false, -8, "E", GDK_KEY_a,            "a" },
    { 1 * PSM_W_W, PSM_W_W, PSM_W_H, false, -7, "F", GDK_KEY_s,            "s" },
    { 2 * PSM_W_W, PSM_W_W, PSM_W_H, false, -5, "G", GDK_KEY_d,            "d" },
    { 3 * PSM_W_W, PSM_W_W, PSM_W_H, false, -3, "A", GDK_KEY_f,            "f" },
    { 4 * PSM_W_W, PSM_W_W, PSM_W_H, false, -1, "B", GDK_KEY_g,            "g" },
    { 5 * PSM_W_W, PSM_W_W, PSM_W_H, false,  0, "C", GDK_KEY_h,            "h" },
    { 6 * PSM_W_W, PSM_W_W, PSM_W_H, false,  2, "D", GDK_KEY_j,            "j" },
    { 7 * PSM_W_W, PSM_W_W, PSM_W_H, false,  4, "E", GDK_KEY_k,            "k" },
    { 8 * PSM_W_W, PSM_W_W, PSM_W_H, false,  5, "F", GDK_KEY_l,            "l" },
    { 9 * PSM_W_W, PSM_W_W, PSM_W_H, false,  7, "G", GDK_KEY_ccedilla,     "ç" },
    {10 * PSM_W_W, PSM_W_W, PSM_W_H, false,  9, "A", GDK_KEY_dead_tilde,   "~" },
    {11 * PSM_W_W, PSM_W_W, PSM_W_H, false, 11, "B", GDK_KEY_bracketright, "]" },
};

typedef struct {
    int midi_note;
    int duration_ms;
    char name[8];
} RecordedNote;

typedef struct {
    int64_t octave;
    int active_key_idx;
    int remap_key_idx;
    bool remap_mode;

    // Gravação e Reprodução
    RecordedNote notes[MAX_NOTES];
    int note_count;
    bool recording;
    int rec_midi_note;
    gint64 rec_start_us;

    bool playing;
    int play_idx;
    int selected_note_idx;
    guint play_timer_id;
    int tempo;     // 50% a 200% (100 = velocidade original gravada)
    int stacatto;  // 20% a 100% (quanto tempo da nota soa antes da pausa)
    bool original_mode;
    bool updating_scales;
    GtkWidget *mode_label_left;
    GtkWidget *mode_label_right;

    GtkWidget *status_label;
    GtkWidget *midi_label;
    GtkWidget *tempo_label;
    GtkWidget *stacatto_label;
    GtkWidget *scale_tempo;
    GtkWidget *scale_stac;
    GtkWidget *btn_play;
    GtkWidget *canvas;
    SDL_AudioDeviceID audio_dev;
    snd_seq_t *seq_handle;
    int midi_port;
    bool midi_connected;
} AppState;

static AppState app_state;

static const char *midi_note_names[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

// =========================================================================
// 2. MOTOR DE ÁUDIO (Onda quadrada estilo buzzer / PC Speaker)
// =========================================================================

static double current_freq = 0.0;
static double audio_phase = 0.0;
static const int SAMPLE_RATE = 44100;

static void audio_callback(void *userdata, Uint8 *stream, int len) {
    Sint16 *buffer = (Sint16 *)stream;
    int samples = len / sizeof(Sint16);
    for (int i = 0; i < samples; i++) {
        if (current_freq <= 0.0) {
            buffer[i] = 0;
        } else {
            buffer[i] = (audio_phase < 0.5) ? 5500 : -5500;
            audio_phase += current_freq / SAMPLE_RATE;
            if (audio_phase >= 1.0) audio_phase -= 1.0;
        }
    }
}

static void init_audio(void) {
    if (SDL_Init(SDL_INIT_AUDIO) < 0) return;
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = SAMPLE_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = 512;
    want.callback = audio_callback;
    app_state.audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (app_state.audio_dev > 0) SDL_PauseAudioDevice(app_state.audio_dev, 0);
}

static void play_freq(double freq) {
    if (app_state.audio_dev <= 0) return;
    SDL_LockAudioDevice(app_state.audio_dev);
    current_freq = freq;
    SDL_UnlockAudioDevice(app_state.audio_dev);
}

static void note_record_start(int midi_note) {
    if (!app_state.recording || app_state.playing) return;
    app_state.rec_midi_note = midi_note;
    app_state.rec_start_us = g_get_monotonic_time();
}

static void note_record_end(void) {
    if (!app_state.recording || app_state.rec_midi_note < 0) return;
    if (app_state.note_count >= MAX_NOTES) return;

    gint64 elapsed_ms = (g_get_monotonic_time() - app_state.rec_start_us) / 1000;
    if (elapsed_ms < 60) elapsed_ms = 60;
    if (elapsed_ms > 2000) elapsed_ms = 2000;

    RecordedNote *rn = &app_state.notes[app_state.note_count++];
    rn->midi_note = app_state.rec_midi_note;
    rn->duration_ms = (int)elapsed_ms;
    snprintf(rn->name, sizeof(rn->name), "%s", midi_note_names[rn->midi_note % 12]);

    app_state.selected_note_idx = app_state.note_count - 1;
    app_state.rec_midi_note = -1;
    gtk_widget_queue_draw(app_state.canvas);
}

static void play_key(int idx) {
    if (idx < 0 || idx >= PSM_KEYS_NUM) {
        play_freq(0.0);
        note_record_end();
        app_state.active_key_idx = -1;
        gtk_widget_queue_draw(app_state.canvas);
        return;
    }

    const PsmKey *k = &psm_kbd[idx];
    int midi_note = (int)(app_state.octave + 2) * 12 + k->semitone_offset;
    double freq = 440.0 * pow(2.0, (midi_note - 69) / 12.0);
    play_freq(freq);

    if (app_state.active_key_idx != idx) {
        note_record_start(midi_note);
    }

    app_state.active_key_idx = idx;
    char buf[128];
    snprintf(buf, sizeof(buf), "Nota: %s (Oitava %ld) | Tecla: [%s] | %.1f Hz | Gravadas: %d",
             k->note_name, app_state.octave, k->key_label, freq, app_state.note_count);
    gtk_label_set_text(GTK_LABEL(app_state.status_label), buf);
    gtk_widget_queue_draw(app_state.canvas);
}

// =========================================================================
// 3. REPRODUÇÃO DA MÚSICA GRAVADA (Play / Stop)
// =========================================================================

static void stop_playback(void) {
    if (app_state.play_timer_id > 0) {
        g_source_remove(app_state.play_timer_id);
        app_state.play_timer_id = 0;
    }
    app_state.playing = false;
    app_state.play_idx = -1;
    app_state.selected_note_idx = -1;
    play_freq(0.0);
    gtk_button_set_label(GTK_BUTTON(app_state.btn_play), "Play (x)");
    gtk_widget_queue_draw(app_state.canvas);
}

static gboolean play_next_step(gpointer user_data);

static gboolean play_silence_step(gpointer user_data) {
    play_freq(0.0);
    int gap_ms = GPOINTER_TO_INT(user_data);
    if (gap_ms < 20) gap_ms = 20;
    app_state.play_timer_id = g_timeout_add(gap_ms, play_next_step, NULL);
    return G_SOURCE_REMOVE;
}

static gboolean play_next_step(gpointer user_data) {
    if (!app_state.playing) return G_SOURCE_REMOVE;

    app_state.play_idx++;
    if (app_state.play_idx >= app_state.note_count) {
        stop_playback();
        gtk_label_set_text(GTK_LABEL(app_state.status_label), "Reprodução concluída.");
        return G_SOURCE_REMOVE;
    }

    RecordedNote *rn = &app_state.notes[app_state.play_idx];
    double freq = 440.0 * pow(2.0, (rn->midi_note - 69) / 12.0);
    play_freq(freq);

    double speed = app_state.tempo / 100.0;
    if (speed < 0.25) speed = 0.25;
    int total_ms = (int)(rn->duration_ms / speed);
    int sound_ms = (int)(total_ms * (app_state.stacatto / 100.0));
    int gap_ms = total_ms - sound_ms;
    if (sound_ms < 30) sound_ms = 30;

    char buf[96];
    snprintf(buf, sizeof(buf), "Tocando nota %d/%d: %s (%.1f Hz)",
             app_state.play_idx + 1, app_state.note_count, rn->name, freq);
    gtk_label_set_text(GTK_LABEL(app_state.status_label), buf);
    gtk_widget_queue_draw(app_state.canvas);

    app_state.play_timer_id = g_timeout_add(sound_ms, play_silence_step, GINT_TO_POINTER(gap_ms));
    return G_SOURCE_REMOVE;
}

static void start_playback(void) {
    if (app_state.note_count == 0) {
        gtk_label_set_text(GTK_LABEL(app_state.status_label), "Nenhuma nota gravada ainda. Ative 'Record' e toque!");
        return;
    }
    stop_playback();
    app_state.playing = true;
    app_state.play_idx = -1;
    gtk_button_set_label(GTK_BUTTON(app_state.btn_play), "Stop");
    play_next_step(NULL);
}

// =========================================================================
// 4. SUPORTE A TECLADO MIDI (ALSA Sequencer - USB e Bluetooth BLE-MIDI)
// =========================================================================

static void connect_midi_inputs(void) {
    if (!app_state.seq_handle) return;
    int my_client = snd_seq_client_id(app_state.seq_handle);
    snd_seq_client_info_t *cinfo;
    snd_seq_port_info_t *pinfo;
    snd_seq_client_info_alloca(&cinfo);
    snd_seq_port_info_alloca(&pinfo);
    snd_seq_client_info_set_client(cinfo, -1);

    bool found = false;
    while (snd_seq_query_next_client(app_state.seq_handle, cinfo) >= 0) {
        int client = snd_seq_client_info_get_client(cinfo);
        if (client == my_client || client == SND_SEQ_CLIENT_SYSTEM) continue;
        snd_seq_port_info_set_client(pinfo, client);
        snd_seq_port_info_set_port(pinfo, -1);
        while (snd_seq_query_next_port(app_state.seq_handle, pinfo) >= 0) {
            unsigned int caps = snd_seq_port_info_get_capability(pinfo);
            if ((caps & (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ)) ==
                (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ)) {
                int port = snd_seq_port_info_get_port(pinfo);
                snd_seq_connect_from(app_state.seq_handle, app_state.midi_port, client, port);
                if (app_state.midi_label) {
                    char msg[128];
                    snprintf(msg, sizeof(msg), "MIDI: %s", snd_seq_client_info_get_name(cinfo));
                    gtk_label_set_text(GTK_LABEL(app_state.midi_label), msg);
                }
                found = true;
            }
        }
    }
    if (!found && app_state.midi_connected && app_state.midi_label) {
        gtk_label_set_text(GTK_LABEL(app_state.midi_label), "MIDI: Aguardando...");
    }
    app_state.midi_connected = found;
}

static gboolean poll_midi_events(gpointer user_data) {
    if (!app_state.seq_handle) return G_SOURCE_CONTINUE;

    static int tick = 0;
    if (++tick >= 100) {
        tick = 0;
        connect_midi_inputs();
    }

    snd_seq_event_t *ev = NULL;
    while (snd_seq_event_input_pending(app_state.seq_handle, 1) > 0) {
        snd_seq_event_input(app_state.seq_handle, &ev);
        if (!ev) continue;
        if (ev->type == SND_SEQ_EVENT_NOTEON && ev->data.note.velocity > 0) {
            int note = ev->data.note.note;
            double freq = 440.0 * pow(2.0, (note - 69) / 12.0);
            play_freq(freq);
            note_record_start(note);
            char buf[96];
            snprintf(buf, sizeof(buf), "MIDI: %s (%.1f Hz)", midi_note_names[note % 12], freq);
            gtk_label_set_text(GTK_LABEL(app_state.status_label), buf);
        } else if (ev->type == SND_SEQ_EVENT_NOTEOFF ||
                  (ev->type == SND_SEQ_EVENT_NOTEON && ev->data.note.velocity == 0)) {
            play_freq(0.0);
            note_record_end();
        }
    }
    return G_SOURCE_CONTINUE;
}

static void init_midi(void) {
    if (snd_seq_open(&app_state.seq_handle, "default", SND_SEQ_OPEN_INPUT, 0) < 0) {
        app_state.seq_handle = NULL;
        return;
    }
    snd_seq_set_client_name(app_state.seq_handle, "Psalmody GTK4");
    app_state.midi_port = snd_seq_create_simple_port(
        app_state.seq_handle, "MIDI In",
        SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
        SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION
    );
    snd_seq_nonblock(app_state.seq_handle, 1);
    connect_midi_inputs();
    g_timeout_add(10, poll_midi_events, NULL);
}

// =========================================================================
// 5. DESENHO DO PENTAGRAMA, NOTAS GRAVADAS E TECLADO
// =========================================================================

static double midi_to_staff_y(int midi_note, double bottom_line_y) {
    static const int diatonic_step[12] = { 0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6 };
    int octave = (midi_note / 12) - 1;
    int step = octave * 7 + diatonic_step[midi_note % 12];
    int ref_step = 4 * 7 + 2; // E4
    return bottom_line_y - (step - ref_step) * 6.0;
}

static double get_kbd_total_width(void) {
    double max_x = 0.0;
    for (int i = 0; i < PSM_KEYS_NUM; i++) {
        double right = psm_kbd[i].x + psm_kbd[i].w;
        if (right > max_x) max_x = right;
    }
    return max_x;
}

static double get_kbd_x(int canvas_width) {
    double total_w = get_kbd_total_width();
    double x = (canvas_width - total_w) / 2.0;
    return (x < KBD_X) ? KBD_X : x;
}

static double get_kbd_total_height(void) {
    double max_h = 0.0;
    for (int i = 0; i < PSM_KEYS_NUM; i++)
        if (psm_kbd[i].h > max_h) max_h = psm_kbd[i].h;
    return max_h;
}

static void get_kbd_transform(int cw, int ch, double *sc, double *ox, double *oy) {
    double base_w = get_kbd_total_width() + 2.0 * KBD_X;
    double base_h = KBD_Y + get_kbd_total_height() + 15.0;
    double sx = (double)cw / base_w;
    double sy = (double)ch / base_h;
    double s = (sx < sy) ? sx : sy;
    if (s < 1.0) s = 1.0;
    *sc = s;
    *ox = (cw - base_w * s) / 2.0;
    *oy = (ch - base_h * s) / 2.0;
    if (*ox < 0.0) *ox = 0.0;
    if (*oy < 0.0) *oy = 0.0;
}

static void desenhar_psalmody(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data) {
    cairo_set_source_rgb(cr, 0.96, 0.96, 0.94);
    cairo_paint(cr);

    double s, ox, oy;
    get_kbd_transform(width, height, &s, &ox, &oy);
    double base_w = get_kbd_total_width() + 2.0 * KBD_X;

    cairo_save(cr);
    cairo_translate(cr, ox, oy);
    cairo_scale(cr, s, s);

    double staff_top = 32.0;
    double staff_bottom = staff_top + 4 * 12.0;
    cairo_set_source_rgb(cr, 0.15, 0.15, 0.15);
    cairo_set_line_width(cr, 1.4);
    for (int i = 0; i < 5; i++) {
        double y = staff_top + i * 12.0;
        cairo_move_to(cr, 20, y);
        cairo_line_to(cr, base_w - 20, y);
        cairo_stroke(cr);
    }

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    int max_visible = ((int)base_w - 60) / 28;
    if (max_visible < 1) max_visible = 1;
    int start_idx = 0;
    if (app_state.note_count > max_visible) {
        start_idx = app_state.note_count - max_visible;
    }

    for (int i = start_idx; i < app_state.note_count; i++) {
        RecordedNote *rn = &app_state.notes[i];
        double nx = 40.0 + (i - start_idx) * 28.0;
        double ny = midi_to_staff_y(rn->midi_note, staff_bottom);

        if (app_state.playing && i == app_state.play_idx) {
            cairo_set_source_rgb(cr, 0.85, 0.15, 0.15); // Vermelho: tocando
        } else if (i == app_state.selected_note_idx) {
            cairo_set_source_rgb(cr, 0.15, 0.45, 0.90); // Azul: selecionada para edição
        } else {
            cairo_set_source_rgb(cr, 0.1, 0.1, 0.1);    // Preto: normal
        }

        cairo_save(cr);
        cairo_translate(cr, nx, ny);
        cairo_scale(cr, 1.25, 0.85);
        cairo_arc(cr, 0, 0, 5.0, 0, 2 * G_PI);
        cairo_fill(cr);
        cairo_restore(cr);

        cairo_set_line_width(cr, 1.8);
        if (ny > staff_top + 24.0) {
            cairo_move_to(cr, nx + 5.5, ny);
            cairo_line_to(cr, nx + 5.5, ny - 26.0);
        } else {
            cairo_move_to(cr, nx - 5.5, ny);
            cairo_line_to(cr, nx - 5.5, ny + 26.0);
        }
        cairo_stroke(cr);

        cairo_set_font_size(cr, 9);
        cairo_move_to(cr, nx - 6, staff_bottom + 24);
        cairo_show_text(cr, rn->name);
    }

    cairo_translate(cr, KBD_X, KBD_Y);
    // Teclas brancas
    for (int i = 0; i < PSM_KEYS_NUM; i++) {
        if (!psm_kbd[i].is_black) {
            if (app_state.remap_key_idx == i)
                cairo_set_source_rgb(cr, 1.0, 0.85, 0.4);
            else if (app_state.active_key_idx == i)
                cairo_set_source_rgb(cr, 0.65, 0.85, 1.0);
            else
                cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);

            cairo_rectangle(cr, psm_kbd[i].x, 0, psm_kbd[i].w, psm_kbd[i].h);
            cairo_fill_preserve(cr);
            cairo_set_source_rgb(cr, 0.0, 0.0, 0.0);
            cairo_stroke(cr);

            cairo_set_font_size(cr, 12);
            cairo_move_to(cr, psm_kbd[i].x + 11, psm_kbd[i].h - 24);
            cairo_show_text(cr, psm_kbd[i].note_name);

            cairo_set_font_size(cr, 10);
            cairo_set_source_rgb(cr, 0.4, 0.4, 0.4);
            cairo_move_to(cr, psm_kbd[i].x + 12, psm_kbd[i].h - 8);
            cairo_show_text(cr, psm_kbd[i].key_label);
        }
    }

    // Teclas pretas
    for (int i = 0; i < PSM_KEYS_NUM; i++) {
        if (psm_kbd[i].is_black) {
            if (app_state.remap_key_idx == i)
                cairo_set_source_rgb(cr, 0.9, 0.55, 0.1);
            else if (app_state.active_key_idx == i)
                cairo_set_source_rgb(cr, 0.25, 0.55, 0.95);
            else
                cairo_set_source_rgb(cr, 0.12, 0.12, 0.12);

            cairo_rectangle(cr, psm_kbd[i].x, 0, psm_kbd[i].w, psm_kbd[i].h);
            cairo_fill(cr);

            cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
            cairo_set_font_size(cr, 9);
            cairo_move_to(cr, psm_kbd[i].x + 3, psm_kbd[i].h - 18);
            cairo_show_text(cr, psm_kbd[i].note_name);

            cairo_set_source_rgb(cr, 0.8, 0.8, 0.8);
            cairo_move_to(cr, psm_kbd[i].x + 6, psm_kbd[i].h - 5);
            cairo_show_text(cr, psm_kbd[i].key_label);
        }
    }
    cairo_restore(cr);
}

// =========================================================================
// 6. EVENTOS DE MOUSE, TECLADO ABNT2 E BOTÕES
// =========================================================================

static int hit_test_key(double x, double y) {
    double s, ox, oy;
    get_kbd_transform(gtk_widget_get_width(app_state.canvas), gtk_widget_get_height(app_state.canvas), &s, &ox, &oy);
    double lx = (x - ox) / s - KBD_X, ly = (y - oy) / s - KBD_Y;
    for (int i = 0; i < PSM_KEYS_NUM; i++)
        if (lx >= psm_kbd[i].x && lx <= psm_kbd[i].x + psm_kbd[i].w && ly >= 0 && ly <= psm_kbd[i].h)
            return i;
    return -1;
}

static int hit_test_note(double x, double y) {
    int cw = gtk_widget_get_width(app_state.canvas);
    int ch = gtk_widget_get_height(app_state.canvas);
    double s, ox, oy;
    get_kbd_transform(cw, ch, &s, &ox, &oy);
    double lx = (x - ox) / s;
    double ly = (y - oy) / s;
    double base_w = get_kbd_total_width() + 2.0 * KBD_X;

    double staff_top = 32.0;
    double staff_bottom = staff_top + 4 * 12.0;
    int max_visible = ((int)base_w - 60) / 28;
    if (max_visible < 1) max_visible = 1;
    int start_idx = 0;
    if (app_state.note_count > max_visible) {
        start_idx = app_state.note_count - max_visible;
    }

    for (int i = start_idx; i < app_state.note_count; i++) {
        double nx = 40.0 + (i - start_idx) * 28.0;
        double ny = midi_to_staff_y(app_state.notes[i].midi_note, staff_bottom);
        if (fabs(lx - nx) <= 12.0 && fabs(ly - ny) <= 14.0) {
            return i;
        }
    }
    return -1;
}

static void delete_note_at(int idx) {
    if (idx < 0 || idx >= app_state.note_count) return;
    for (int i = idx; i < app_state.note_count - 1; i++) {
        app_state.notes[i] = app_state.notes[i + 1];
    }
    app_state.note_count--;
    if (app_state.note_count == 0) {
        app_state.selected_note_idx = (app_state.note_count == 0) ? -1 : (idx > 0 ? idx - 1 : 0);
    } else if (idx > 0) {
        app_state.selected_note_idx = idx - 1;
    } else {
        app_state.selected_note_idx = 0;
    }
    gtk_label_set_text(GTK_LABEL(app_state.status_label), "Nota apagada do pentagrama.");
    gtk_widget_queue_draw(app_state.canvas);
}

static void on_canvas_pressed(GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data) {
    if (y < KBD_Y - 5) {
        int note_idx = hit_test_note(x, y);
        if (note_idx >= 0) {
            guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));
            if (button == 3) {
                delete_note_at(note_idx);
            } else {
                app_state.selected_note_idx = note_idx;
                RecordedNote *rn = &app_state.notes[note_idx];
                char buf[128];
                snprintf(buf, sizeof(buf),
                         "Nota #%d (%s) selecionada | Setas Cima/Baixo: altura | Delete: apagar",
                         note_idx + 1, rn->name);
                gtk_label_set_text(GTK_LABEL(app_state.status_label), buf);
                gtk_widget_queue_draw(app_state.canvas);
            }
        } else {
            app_state.selected_note_idx = -1;
            gtk_widget_queue_draw(app_state.canvas);
        }
        return;
    }

    int idx = hit_test_key(x, y);
    if (idx == -1) return;

    if (app_state.remap_mode) {
        app_state.remap_key_idx = idx;
        char buf[128];
        snprintf(buf, sizeof(buf), "Pressione a nova tecla do teclado para a nota %s...", psm_kbd[idx].note_name);
        gtk_label_set_text(GTK_LABEL(app_state.status_label), buf);
        gtk_widget_queue_draw(app_state.canvas);
    } else {
        play_key(idx);
    }
}

static void on_canvas_released(GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data) {
    if (!app_state.remap_mode) play_key(-1);
}

static gboolean on_key_pressed(GtkEventControllerKey *controller, guint keyval, guint keycode, GdkModifierType state, gpointer user_data) {
    if (keyval == GDK_KEY_Left || keyval == GDK_KEY_Right) {
        if (app_state.note_count > 0) {
            if (app_state.selected_note_idx < 0 || app_state.selected_note_idx >= app_state.note_count) {
                app_state.selected_note_idx = (keyval == GDK_KEY_Left) ? app_state.note_count - 1 : 0;
            } else if (keyval == GDK_KEY_Left && app_state.selected_note_idx > 0) {
                app_state.selected_note_idx--;
            } else if (keyval == GDK_KEY_Right && app_state.selected_note_idx < app_state.note_count - 1) {
                app_state.selected_note_idx++;
            }
            gtk_widget_queue_draw(app_state.canvas);
        }
        return TRUE;
    }
    if (app_state.remap_key_idx >= 0) {
        PsmKey *k = &psm_kbd[app_state.remap_key_idx];
        k->keyval = keyval;
        const char *name = gdk_keyval_name(keyval);
        snprintf(k->key_label, sizeof(k->key_label), "%.3s", name ? name : "?");
        char buf[128];
        snprintf(buf, sizeof(buf), "Nota %s remapeada para [%s]!", k->note_name, k->key_label);
        gtk_label_set_text(GTK_LABEL(app_state.status_label), buf);
        app_state.remap_key_idx = -1;
        gtk_widget_queue_draw(app_state.canvas);
        return TRUE;
    }

    if (app_state.selected_note_idx >= 0 && app_state.selected_note_idx < app_state.note_count) {
        if (keyval == GDK_KEY_Delete || keyval == GDK_KEY_BackSpace) {
            delete_note_at(app_state.selected_note_idx);
            return TRUE;
        }
        if (keyval == GDK_KEY_Up || keyval == GDK_KEY_Down) {
            RecordedNote *rn = &app_state.notes[app_state.selected_note_idx];
            int delta = (keyval == GDK_KEY_Up) ? 1 : -1;
            int new_midi = rn->midi_note + delta;
            if (new_midi >= 24 && new_midi <= 108) {
                rn->midi_note = new_midi;
                snprintf(rn->name, sizeof(rn->name), "%s", midi_note_names[new_midi % 12]);
                double freq = 440.0 * pow(2.0, (new_midi - 69) / 12.0);
                play_freq(freq);

                char buf[128];
                snprintf(buf, sizeof(buf),
                         "Nota #%d alterada para %s (%.1f Hz) | Setas: altura | Delete: apagar",
                         app_state.selected_note_idx + 1, rn->name, freq);
                gtk_label_set_text(GTK_LABEL(app_state.status_label), buf);
                gtk_widget_queue_draw(app_state.canvas);
            }
            return TRUE;
        }
    }

    if (keyval >= GDK_KEY_1 && keyval <= GDK_KEY_7) {
        app_state.octave = keyval - GDK_KEY_0;
        char buf[64];
        snprintf(buf, sizeof(buf), "Oitava alterada para: %ld", app_state.octave);
        gtk_label_set_text(GTK_LABEL(app_state.status_label), buf);
        return TRUE;
    }

    guint lower = gdk_keyval_to_lower(keyval);
    if (lower == GDK_KEY_asciitilde) lower = GDK_KEY_dead_tilde;
    if (lower == GDK_KEY_dead_acute) lower = GDK_KEY_acute;

    for (int i = 0; i < PSM_KEYS_NUM; i++) {
        if (psm_kbd[i].keyval == keyval || psm_kbd[i].keyval == lower) {
            play_key(i);
            return TRUE;
        }
    }
    return FALSE;
}

static void on_key_released(GtkEventControllerKey *controller, guint keyval, guint keycode, GdkModifierType state, gpointer user_data) {
    if (app_state.remap_key_idx < 0) play_key(-1);
}

static void on_record_toggled(GtkToggleButton *btn, gpointer user_data) {
    app_state.recording = gtk_toggle_button_get_active(btn);
    if (app_state.recording && app_state.playing) stop_playback();
    gtk_label_set_text(GTK_LABEL(app_state.status_label),
                       app_state.recording
                           ? "Gravando! Toque no teclado do PC, mouse ou MIDI."
                           : "Gravação pausada.");
}

static void on_play_clicked(GtkButton *btn, gpointer user_data) {
    if (app_state.playing) stop_playback();
    else start_playback();
}

static void on_clear_clicked(GtkButton *btn, gpointer user_data) {
    stop_playback();
    app_state.note_count = 0;
    gtk_label_set_text(GTK_LABEL(app_state.status_label), "Pentagrama limpo.");
    gtk_widget_queue_draw(app_state.canvas);
}

static void on_remap_toggled(GtkToggleButton *btn, gpointer user_data) {
    app_state.remap_mode = gtk_toggle_button_get_active(btn);
    app_state.remap_key_idx = -1;
    gtk_label_set_text(GTK_LABEL(app_state.status_label),
                       app_state.remap_mode
                           ? "Modo Remapear: clique numa tecla do piano e aperte a tecla do PC."
                           : "Modo normal ativado.");
    gtk_widget_queue_draw(app_state.canvas);
}

static int get_min_real_stacatto_pct(void) {
    if (app_state.note_count <= 0) return 20;
    double speed = app_state.tempo / 100.0;
    if (speed < 0.25) speed = 0.25;
    int max_min_pct = 1;
    for (int i = 0; i < app_state.note_count; i++) {
        int total_ms = (int)(app_state.notes[i].duration_ms / speed);
        if (total_ms > 0) {
            int pct = (int)ceil((30.0 * 100.0) / total_ms);
            if (pct > max_min_pct) max_min_pct = pct;
        }
    }
    if (max_min_pct > 100) max_min_pct = 100;
    if (max_min_pct < 1) max_min_pct = 1;
    return max_min_pct;
}

static void update_tempo_label(void) {
    char buf[16];
    if (app_state.original_mode) {
        int lvl = (int)round(((app_state.tempo - 50) * 9.0) / 150.0);
        if (lvl < 0) lvl = 0;
        if (lvl > 9) lvl = 9;
        snprintf(buf, sizeof(buf), "%d", lvl);
    } else {
        snprintf(buf, sizeof(buf), "%d%%", app_state.tempo);
    }
    gtk_label_set_text(GTK_LABEL(app_state.tempo_label), buf);
}

static void update_stacatto_label(void) {
    char buf[16];
    if (app_state.original_mode) {
        int lvl = (int)round(((100 - app_state.stacatto) * 9.0) / 80.0);
        if (lvl < 0) lvl = 0;
        if (lvl > 9) lvl = 9;
        snprintf(buf, sizeof(buf), "%d", lvl);
    } else {
        snprintf(buf, sizeof(buf), "%d%%", app_state.stacatto);
    }
    gtk_label_set_text(GTK_LABEL(app_state.stacatto_label), buf);
}

static void on_tempo_changed(GtkRange *range, gpointer user_data) {
    if (app_state.updating_scales) return;
    double val = gtk_range_get_value(range);
    if (app_state.original_mode) {
        int lvl = (int)round(val);
        app_state.tempo = 50 + (int)round((lvl * 150.0) / 9.0);
    } else {
        app_state.tempo = (int)round(val);
        int min_real = get_min_real_stacatto_pct();
        if (app_state.stacatto < min_real) {
            app_state.stacatto = min_real;
            app_state.updating_scales = true;
            gtk_range_set_value(GTK_RANGE(app_state.scale_stac), app_state.stacatto);
            app_state.updating_scales = false;
            update_stacatto_label();
        }
    }
    update_tempo_label();
}

static void on_stacatto_changed(GtkRange *range, gpointer user_data) {
    if (app_state.updating_scales) return;
    double val = gtk_range_get_value(range);
    if (app_state.original_mode) {
        int lvl = (int)round(val);
        app_state.stacatto = 100 - (int)round((lvl * 80.0) / 9.0);
    } else {
        int min_real = get_min_real_stacatto_pct();
        int pct = (int)round(val);
        if (pct < min_real) {
            pct = min_real;
            app_state.updating_scales = true;
            gtk_range_set_value(GTK_RANGE(range), pct);
            app_state.updating_scales = false;
        }
        app_state.stacatto = pct;
    }
    update_stacatto_label();
}

static void on_mode_toggled(GObject *obj, GParamSpec *pspec, gpointer user_data) {
    app_state.original_mode = gtk_switch_get_active(GTK_SWITCH(obj));

    app_state.updating_scales = true;
    if (app_state.original_mode) {
        gtk_range_set_range(GTK_RANGE(app_state.scale_tempo), 0, 9);
        gtk_range_set_increments(GTK_RANGE(app_state.scale_tempo), 1, 1);
        int t_lvl = (int)round(((app_state.tempo - 50) * 9.0) / 150.0);
        if (t_lvl < 0) t_lvl = 0; if (t_lvl > 9) t_lvl = 9;
        gtk_range_set_value(GTK_RANGE(app_state.scale_tempo), t_lvl);

        gtk_range_set_range(GTK_RANGE(app_state.scale_stac), 0, 9);
        gtk_range_set_increments(GTK_RANGE(app_state.scale_stac), 1, 1);
        int s_lvl = (int)round(((100 - app_state.stacatto) * 9.0) / 80.0);
        if (s_lvl < 0) s_lvl = 0; if (s_lvl > 9) s_lvl = 9;
        gtk_range_set_value(GTK_RANGE(app_state.scale_stac), s_lvl);
    } else {
        gtk_range_set_range(GTK_RANGE(app_state.scale_tempo), 50, 200);
        gtk_range_set_increments(GTK_RANGE(app_state.scale_tempo), 5, 10);
        gtk_range_set_value(GTK_RANGE(app_state.scale_tempo), app_state.tempo);

        int min_real = get_min_real_stacatto_pct();
        if (app_state.stacatto < min_real) app_state.stacatto = min_real;
        gtk_range_set_range(GTK_RANGE(app_state.scale_stac), 1, 100);
        gtk_range_set_increments(GTK_RANGE(app_state.scale_stac), 1, 5);
        gtk_range_set_value(GTK_RANGE(app_state.scale_stac), app_state.stacatto);
    }
    app_state.updating_scales = false;
    update_tempo_label();
    update_stacatto_label();
}

// =========================================================================
// 6.5. SALVAR E ABRIR MÚSICAS (.psm)
// =========================================================================

static void on_save_psm_finish(GObject *source, GAsyncResult *res, gpointer user_data) {
    GtkFileDialog *dialog = GTK_FILE_DIALOG(source);
    GError *error = NULL;
    GFile *file = gtk_file_dialog_save_finish(dialog, res, &error);
    if (file) {
        char *path = g_file_get_path(file);

        if (path) {
            FILE *fp = fopen(path, "w");
            if (fp) {
                fprintf(fp, "TEMPO %d\n", app_state.tempo);
                fprintf(fp, "STACATTO %d\n", app_state.stacatto);
                for (int i = 0; i < app_state.note_count; i++) {
                    RecordedNote *rn = &app_state.notes[i];
                    fprintf(fp, "%d %d %s\n", rn->midi_note, rn->duration_ms, rn->name);
                }
                fclose(fp);
                char msg[256];
                snprintf(msg, sizeof(msg), "Música salva (%d notas): %s", app_state.note_count, path);
                gtk_label_set_text(GTK_LABEL(app_state.status_label), msg);
            } else {
                gtk_label_set_text(GTK_LABEL(app_state.status_label), "Erro ao abrir arquivo para escrita.");
            }
            g_free(path);
        }
        g_object_unref(file);
    } else if (error) {
        g_error_free(error);
    }
    g_object_unref(dialog);
}

static void on_load_psm_finish(GObject *source, GAsyncResult *res, gpointer user_data) {
    GtkFileDialog *dialog = GTK_FILE_DIALOG(source);
    GtkWindow *main_win = GTK_WINDOW(user_data);
    GError *error = NULL;
    GFile *file = gtk_file_dialog_open_finish(dialog, res, &error);
    if (file) {
        char *check_path = g_file_get_path(file);
        if (check_path) {
            const char *ext = strrchr(check_path, '.');
            if (!ext || g_ascii_strcasecmp(ext, ".psm") != 0) {
                GtkAlertDialog *alert = gtk_alert_dialog_new("Tipo de arquivo inválido");
                gtk_alert_dialog_set_detail(alert, "Apenas arquivos no formato Psalmody (.psm) podem ser importados.");
                const char *buttons[] = { "OK", NULL };
                gtk_alert_dialog_set_buttons(alert, buttons);
                gtk_alert_dialog_set_modal(alert, TRUE);
                gtk_alert_dialog_choose(alert, main_win, NULL, NULL, NULL);
                g_free(check_path);
                g_object_unref(file);
                g_object_unref(dialog);
                return;
            }
            g_free(check_path);
        }
        char *path = g_file_get_path(file);

        if (path) {
            FILE *fp = fopen(path, "r");
            if (fp) {
                stop_playback();
                app_state.note_count = 0;

                char line[128];
                while (fgets(line, sizeof(line), fp)) {
                    int val;
                    if (sscanf(line, "TEMPO %d", &val) == 1) {
                        app_state.tempo = val;
                        gtk_range_set_value(GTK_RANGE(app_state.scale_tempo), val);
                    } else if (sscanf(line, "STACATTO %d", &val) == 1) {
                        app_state.stacatto = val;
                        gtk_range_set_value(GTK_RANGE(app_state.scale_stac), val);
                    } else if (app_state.note_count < MAX_NOTES) {
                        int midi, dur;
                        char name[8];
                        if (sscanf(line, "%d %d %7s", &midi, &dur, name) == 3) {
                            RecordedNote *rn = &app_state.notes[app_state.note_count++];
                            rn->midi_note = midi;
                            rn->duration_ms = dur;
                            snprintf(rn->name, sizeof(rn->name), "%s", name);
                        }
                    }
                }
                fclose(fp);
                gtk_widget_queue_draw(app_state.canvas);

                char msg[256];
                snprintf(msg, sizeof(msg), "Música carregada (%d notas): %s", app_state.note_count, path);
                gtk_label_set_text(GTK_LABEL(app_state.status_label), msg);
            } else {
                gtk_label_set_text(GTK_LABEL(app_state.status_label), "Erro ao abrir o arquivo selecionado.");
            }
            g_free(path);
        }
        g_object_unref(file);
    } else if (error) {
        g_error_free(error);
    }
    g_object_unref(dialog);
}

static void on_load_clicked(GtkButton *btn, gpointer user_data) {
    GtkWidget *window = gtk_widget_get_ancestor(GTK_WIDGET(btn), GTK_TYPE_WINDOW);
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Abrir Música (.psm)");

    GtkFileFilter *filter_psm = gtk_file_filter_new();
    gtk_file_filter_set_name(filter_psm, "Música Psalmody (*.psm)");
    gtk_file_filter_add_pattern(filter_psm, "*.psm");
    gtk_file_filter_add_pattern(filter_psm, "*.PSM");

    GtkFileFilter *filter_all = gtk_file_filter_new();
    gtk_file_filter_set_name(filter_all, "Todos os arquivos (*.*)");
    gtk_file_filter_add_pattern(filter_all, "*");

    GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, filter_psm);
    g_list_store_append(filters, filter_all);

    gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
    gtk_file_dialog_set_default_filter(dialog, filter_psm);

    g_object_unref(filter_psm);
    g_object_unref(filter_all);
    g_object_unref(filters);

    gtk_file_dialog_open(dialog, GTK_WINDOW(window), NULL, on_load_psm_finish, window);
}

// =========================================================================
// 7. INICIALIZAÇÃO
// =========================================================================

// =========================================================================
// 6.6. EXPORTAÇÃO PARA .WAV E .MID
// =========================================================================

static void write_le16(FILE *fp, uint16_t v) {
    uint8_t b[2] = { (uint8_t)(v & 0xFF), (uint8_t)((v >> 8) & 0xFF) };
    fwrite(b, 1, 2, fp);
}

static void write_le32(FILE *fp, uint32_t v) {
    uint8_t b[4] = {
        (uint8_t)(v & 0xFF), (uint8_t)((v >> 8) & 0xFF),
        (uint8_t)((v >> 16) & 0xFF), (uint8_t)((v >> 24) & 0xFF)
    };
    fwrite(b, 1, 4, fp);
}

static void write_be16(FILE *fp, uint16_t v) {
    uint8_t b[2] = { (uint8_t)((v >> 8) & 0xFF), (uint8_t)(v & 0xFF) };
    fwrite(b, 1, 2, fp);
}

static void write_be32(FILE *fp, uint32_t v) {
    uint8_t b[4] = {
        (uint8_t)((v >> 24) & 0xFF), (uint8_t)((v >> 16) & 0xFF),
        (uint8_t)((v >> 8) & 0xFF), (uint8_t)(v & 0xFF)
    };
    fwrite(b, 1, 4, fp);
}

static void write_vlq(FILE *fp, uint32_t val) {
    uint8_t buf[4];
    int idx = 0;
    buf[idx++] = val & 0x7F;
    while ((val >>= 7) > 0) {
        buf[idx++] = (val & 0x7F) | 0x80;
    }
    for (int i = idx - 1; i >= 0; i--) {
        fputc(buf[i], fp);
    }
}

static bool export_wav_file(const char *path) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;

    double speed = app_state.tempo / 100.0;
    if (speed < 0.25) speed = 0.25;

    uint32_t total_samples = 0;
    for (int i = 0; i < app_state.note_count; i++) {
        int total_ms = (int)(app_state.notes[i].duration_ms / speed);
        int sound_ms = (int)(total_ms * (app_state.stacatto / 100.0));
        if (sound_ms < 30) sound_ms = 30;
        int gap_ms = total_ms - sound_ms;
        if (gap_ms < 20) gap_ms = 20;
        total_samples += (uint32_t)((sound_ms + gap_ms) * (SAMPLE_RATE / 1000.0));
    }

    uint32_t data_size = total_samples * sizeof(int16_t);
    fwrite("RIFF", 1, 4, fp);
    write_le32(fp, 36 + data_size);
    fwrite("WAVEfmt ", 1, 8, fp);
    write_le32(fp, 16);
    write_le16(fp, 1); // PCM
    write_le16(fp, 1); // Mono
    write_le32(fp, SAMPLE_RATE);
    write_le32(fp, SAMPLE_RATE * 2);
    write_le16(fp, 2);
    write_le16(fp, 16);
    fwrite("data", 1, 4, fp);
    write_le32(fp, data_size);

    double phase = 0.0;
    for (int i = 0; i < app_state.note_count; i++) {
        RecordedNote *rn = &app_state.notes[i];
        double freq = 440.0 * pow(2.0, (rn->midi_note - 69) / 12.0);
        int total_ms = (int)(rn->duration_ms / speed);
        int sound_ms = (int)(total_ms * (app_state.stacatto / 100.0));
        if (sound_ms < 30) sound_ms = 30;
        int gap_ms = total_ms - sound_ms;
        if (gap_ms < 20) gap_ms = 20;

        uint32_t sound_samples = (uint32_t)(sound_ms * (SAMPLE_RATE / 1000.0));
        uint32_t gap_samples = (uint32_t)(gap_ms * (SAMPLE_RATE / 1000.0));

        for (uint32_t s = 0; s < sound_samples; s++) {
            int16_t sample = (phase < 0.5) ? 5500 : -5500;
            write_le16(fp, (uint16_t)sample);
            phase += freq / SAMPLE_RATE;
            if (phase >= 1.0) phase -= 1.0;
        }
        for (uint32_t s = 0; s < gap_samples; s++) {
            write_le16(fp, 0);
        }
    }

    fclose(fp);
    return true;
}

static bool export_midi_file(const char *path) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;

    const uint16_t ppq = 480; // Ticks por semínima (120 BPM = 500ms por semínima -> ~0.96 tick/ms)
    double speed = app_state.tempo / 100.0;
    if (speed < 0.25) speed = 0.25;

    // Header MThd
    fwrite("MThd", 1, 4, fp);
    write_be32(fp, 6);
    write_be16(fp, 0);   // Formato 0 (faixa única)
    write_be16(fp, 1);   // 1 faixa
    write_be16(fp, ppq);

    // Track MTrk (salva tamanho como placeholder e preenche depois)
    fwrite("MTrk", 1, 4, fp);
    long len_pos = ftell(fp);
    write_be32(fp, 0);
    long track_start = ftell(fp);

    // Tempo: 120 BPM (500000 us/semínima)
    write_vlq(fp, 0);
    fputc(0xFF, fp); fputc(0x51, fp); fputc(0x03, fp);
    fputc(0x07, fp); fputc(0xA1, fp); fputc(0x20, fp);

    for (int i = 0; i < app_state.note_count; i++) {
        RecordedNote *rn = &app_state.notes[i];
        int total_ms = (int)(rn->duration_ms / speed);
        int sound_ms = (int)(total_ms * (app_state.stacatto / 100.0));
        if (sound_ms < 30) sound_ms = 30;
        int gap_ms = total_ms - sound_ms;
        if (gap_ms < 20) gap_ms = 20;

        uint32_t sound_ticks = (uint32_t)(sound_ms * (ppq / 500.0));
        uint32_t gap_ticks = (uint32_t)(gap_ms * (ppq / 500.0));

        // Note On
        write_vlq(fp, (i == 0) ? 0 : gap_ticks);
        fputc(0x90, fp);
        fputc(rn->midi_note & 0x7F, fp);
        fputc(100, fp);

        // Note Off
        write_vlq(fp, sound_ticks);
        fputc(0x80, fp);
        fputc(rn->midi_note & 0x7F, fp);
        fputc(0, fp);
    }

    // End of Track
    write_vlq(fp, 0);
    fputc(0xFF, fp); fputc(0x2F, fp); fputc(0x00, fp);

    long track_end = ftell(fp);
    fseek(fp, len_pos, SEEK_SET);
    write_be32(fp, (uint32_t)(track_end - track_start));

    fclose(fp);
    return true;
}

static void on_export_wav_finish(GObject *source, GAsyncResult *res, gpointer user_data) {
    GtkFileDialog *dialog = GTK_FILE_DIALOG(source);
    GError *error = NULL;
    GFile *file = gtk_file_dialog_save_finish(dialog, res, &error);
    if (file) {
        char *path = g_file_get_path(file);
        if (path) {
            if (export_wav_file(path)) {
                char msg[256];
                snprintf(msg, sizeof(msg), "Áudio WAV exportado: %s", path);
                gtk_label_set_text(GTK_LABEL(app_state.status_label), msg);
            } else {
                gtk_label_set_text(GTK_LABEL(app_state.status_label), "Erro ao exportar arquivo WAV.");
            }
            g_free(path);
        }
        g_object_unref(file);
    } else if (error) {
        g_error_free(error);
    }
    g_object_unref(dialog);
}

static void on_export_midi_finish(GObject *source, GAsyncResult *res, gpointer user_data) {
    GtkFileDialog *dialog = GTK_FILE_DIALOG(source);
    GError *error = NULL;
    GFile *file = gtk_file_dialog_save_finish(dialog, res, &error);
    if (file) {
        char *path = g_file_get_path(file);
        if (path) {
            if (export_midi_file(path)) {
                char msg[256];
                snprintf(msg, sizeof(msg), "Arquivo MIDI exportado: %s", path);
                gtk_label_set_text(GTK_LABEL(app_state.status_label), msg);
            } else {
                gtk_label_set_text(GTK_LABEL(app_state.status_label), "Erro ao exportar arquivo MIDI.");
            }
            g_free(path);
        }
        g_object_unref(file);
    } else if (error) {
        g_error_free(error);
    }
    g_object_unref(dialog);
}

static void on_fmt_psm_clicked(GtkButton *btn, gpointer user_data) {
    GtkWidget *chooser_win = GTK_WIDGET(user_data);
    GtkWidget *main_win = GTK_WIDGET(gtk_window_get_transient_for(GTK_WINDOW(chooser_win)));
    gtk_window_destroy(GTK_WINDOW(chooser_win));

    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Salvar Música (.psm)");
    gtk_file_dialog_set_initial_name(dialog, "musica.psm");
    gtk_file_dialog_save(dialog, GTK_WINDOW(main_win), NULL, on_save_psm_finish, NULL);
}

static void on_fmt_wav_clicked(GtkButton *btn, gpointer user_data) {
    GtkWidget *chooser_win = GTK_WIDGET(user_data);
    GtkWidget *main_win = GTK_WIDGET(gtk_window_get_transient_for(GTK_WINDOW(chooser_win)));
    gtk_window_destroy(GTK_WINDOW(chooser_win));

    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Exportar WAV");
    gtk_file_dialog_set_initial_name(dialog, "musica.wav");
    gtk_file_dialog_save(dialog, GTK_WINDOW(main_win), NULL, on_export_wav_finish, NULL);
}

static void on_fmt_midi_clicked(GtkButton *btn, gpointer user_data) {
    GtkWidget *chooser_win = GTK_WIDGET(user_data);
    GtkWidget *main_win = GTK_WIDGET(gtk_window_get_transient_for(GTK_WINDOW(chooser_win)));
    gtk_window_destroy(GTK_WINDOW(chooser_win));

    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Exportar MIDI");
    gtk_file_dialog_set_initial_name(dialog, "musica.mid");
    gtk_file_dialog_save(dialog, GTK_WINDOW(main_win), NULL, on_export_midi_finish, NULL);
}

static void on_save_menu_clicked(GtkButton *btn, gpointer user_data) {
    GtkWidget *main_win = gtk_widget_get_ancestor(GTK_WIDGET(btn), GTK_TYPE_WINDOW);
    if (app_state.note_count == 0) {
        GtkAlertDialog *alert = gtk_alert_dialog_new("Nada para salvar");
        gtk_alert_dialog_set_detail(alert, "O pentagrama está vazio. Grave algumas notas ou abra um arquivo .psm antes de salvar.");
        const char *buttons[] = { "OK", NULL };
        gtk_alert_dialog_set_buttons(alert, buttons);
        gtk_alert_dialog_set_modal(alert, TRUE);
        gtk_alert_dialog_choose(alert, GTK_WINDOW(main_win), NULL, NULL, NULL);
        return;
    }

    GtkWidget *win = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(win), "Escolher formato para salvar");
    gtk_window_set_transient_for(GTK_WINDOW(win), GTK_WINDOW(main_win));
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(win), 280, -1);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    gtk_window_set_child(GTK_WINDOW(win), box);

    GtkWidget *lbl = gtk_label_new("Em qual formato deseja salvar?");
    gtk_box_append(GTK_BOX(box), lbl);

    GtkWidget *b_psm = gtk_button_new_with_label("Psalmody (.psm)");
    g_signal_connect(b_psm, "clicked", G_CALLBACK(on_fmt_psm_clicked), win);
    gtk_box_append(GTK_BOX(box), b_psm);

    GtkWidget *b_wav = gtk_button_new_with_label("Áudio WAV (.wav)");
    g_signal_connect(b_wav, "clicked", G_CALLBACK(on_fmt_wav_clicked), win);
    gtk_box_append(GTK_BOX(box), b_wav);

    GtkWidget *b_mid = gtk_button_new_with_label("MIDI (.mid)");
    g_signal_connect(b_mid, "clicked", G_CALLBACK(on_fmt_midi_clicked), win);
    gtk_box_append(GTK_BOX(box), b_mid);

    gtk_window_present(GTK_WINDOW(win));
}

static void activate(GtkApplication *app, gpointer user_data) {
    app_state.octave = 4;
    app_state.active_key_idx = -1;
    app_state.remap_key_idx = -1;
    app_state.rec_midi_note = -1;
    app_state.play_idx = -1;
    app_state.tempo = 100;
    app_state.stacatto = 85;
    app_state.original_mode = false;
    app_state.updating_scales = false;

    init_audio();

    GtkWidget *window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(window), "Psalmody (C + GTK4 + SDL2 + MIDI)");
    gtk_window_set_default_size(GTK_WINDOW(window), 660, 380);

    GtkEventController *key_ctrl = gtk_event_controller_key_new();
    g_signal_connect(key_ctrl, "key-pressed", G_CALLBACK(on_key_pressed), NULL);
    g_signal_connect(key_ctrl, "key-released", G_CALLBACK(on_key_released), NULL);
    gtk_widget_add_controller(window, key_ctrl);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(vbox, 12);
    gtk_widget_set_margin_bottom(vbox, 12);
    gtk_widget_set_margin_start(vbox, 12);
    gtk_widget_set_margin_end(vbox, 12);
    gtk_window_set_child(GTK_WINDOW(window), vbox);

    // Linha 1: Record, Play, Limpar, Salvar, Abrir, Remapear, MIDI
    GtkWidget *hbox1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_append(GTK_BOX(vbox), hbox1);

    GtkWidget *btn_rec = gtk_toggle_button_new_with_label("Record");
    g_signal_connect(btn_rec, "toggled", G_CALLBACK(on_record_toggled), NULL);
    gtk_box_append(GTK_BOX(hbox1), btn_rec);

    app_state.btn_play = gtk_button_new_with_label("Play (x)");
    g_signal_connect(app_state.btn_play, "clicked", G_CALLBACK(on_play_clicked), NULL);
    gtk_box_append(GTK_BOX(hbox1), app_state.btn_play);

    GtkWidget *btn_clear = gtk_button_new_with_label("Limpar");
    g_signal_connect(btn_clear, "clicked", G_CALLBACK(on_clear_clicked), NULL);
    gtk_box_append(GTK_BOX(hbox1), btn_clear);

    GtkWidget *btn_save = gtk_button_new_with_label("Salvar");
    g_signal_connect(btn_save, "clicked", G_CALLBACK(on_save_menu_clicked), NULL);
    gtk_box_append(GTK_BOX(hbox1), btn_save);

    GtkWidget *btn_load = gtk_button_new_with_label("Abrir");
    g_signal_connect(btn_load, "clicked", G_CALLBACK(on_load_clicked), NULL);
    gtk_box_append(GTK_BOX(hbox1), btn_load);



    GtkWidget *btn_remap = gtk_toggle_button_new_with_label("Remapear Tecla");
    g_signal_connect(btn_remap, "toggled", G_CALLBACK(on_remap_toggled), NULL);
    gtk_box_append(GTK_BOX(hbox1), btn_remap);

    app_state.midi_label = gtk_label_new("MIDI: Aguardando...");
    gtk_box_append(GTK_BOX(hbox1), app_state.midi_label);

    // Linha 2: Sliders de Tempo e Stacatto com porcentagem
    GtkWidget *hbox2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(vbox), hbox2);

    gtk_box_append(GTK_BOX(hbox2), gtk_label_new("Tempo:"));
    app_state.scale_tempo = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 50, 200, 5);
    gtk_widget_set_hexpand(app_state.scale_tempo, TRUE);
    gtk_range_set_value(GTK_RANGE(app_state.scale_tempo), app_state.tempo);
    g_signal_connect(app_state.scale_tempo, "value-changed", G_CALLBACK(on_tempo_changed), NULL);
    gtk_box_append(GTK_BOX(hbox2), app_state.scale_tempo);

    app_state.tempo_label = gtk_label_new("100%");
    gtk_widget_set_size_request(app_state.tempo_label, 42, -1);
    gtk_box_append(GTK_BOX(hbox2), app_state.tempo_label);

    gtk_box_append(GTK_BOX(hbox2), gtk_label_new("Stacatto:"));
    app_state.scale_stac = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 1, 100, 1);
    gtk_widget_set_hexpand(app_state.scale_stac, TRUE);
    gtk_range_set_value(GTK_RANGE(app_state.scale_stac), app_state.stacatto);
    g_signal_connect(app_state.scale_stac, "value-changed", G_CALLBACK(on_stacatto_changed), NULL);
    gtk_box_append(GTK_BOX(hbox2), app_state.scale_stac);

    app_state.stacatto_label = gtk_label_new("85%");
    gtk_widget_set_size_request(app_state.stacatto_label, 42, -1);
    gtk_box_append(GTK_BOX(hbox2), app_state.stacatto_label);

    app_state.mode_label_left = gtk_label_new("Modo Porcentagem");
    gtk_widget_set_size_request(app_state.mode_label_left, 120, -1);
    gtk_label_set_xalign(GTK_LABEL(app_state.mode_label_left), 1.0);
    gtk_box_append(GTK_BOX(hbox2), app_state.mode_label_left);

    GtkWidget *sw_mode = gtk_switch_new();
    gtk_widget_set_valign(sw_mode, GTK_ALIGN_CENTER);
    g_signal_connect(sw_mode, "notify::active", G_CALLBACK(on_mode_toggled), NULL);
    gtk_box_append(GTK_BOX(hbox2), sw_mode);

    app_state.mode_label_right = gtk_label_new("Modo 0-9");
    gtk_widget_set_size_request(app_state.mode_label_right, 75, -1);
    gtk_label_set_xalign(GTK_LABEL(app_state.mode_label_right), 0.0);
    gtk_box_append(GTK_BOX(hbox2), app_state.mode_label_right);

    // Área de desenho (pentagrama + notas + teclado)
    app_state.canvas = gtk_drawing_area_new();
    gtk_widget_set_size_request(app_state.canvas, (int)get_kbd_total_width() + 2 * KBD_X, 260);
    gtk_widget_set_vexpand(app_state.canvas, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(app_state.canvas), desenhar_psalmody, NULL, NULL);

    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
    g_signal_connect(click, "pressed", G_CALLBACK(on_canvas_pressed), NULL);
    g_signal_connect(click, "released", G_CALLBACK(on_canvas_released), NULL);
    gtk_widget_add_controller(app_state.canvas, GTK_EVENT_CONTROLLER(click));
    gtk_box_append(GTK_BOX(vbox), app_state.canvas);

    app_state.status_label = gtk_label_new("Ative 'Record' e toque para gravar notas no pentagrama!");
    gtk_box_append(GTK_BOX(vbox), app_state.status_label);

    init_midi();
    gtk_window_present(GTK_WINDOW(window));
}

int main(int argc, char **argv) {
    GtkApplication *app = gtk_application_new("br.psalmody.gtkport", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    stop_playback();
    if (app_state.seq_handle) snd_seq_close(app_state.seq_handle);
    if (app_state.audio_dev > 0) SDL_CloseAudioDevice(app_state.audio_dev);
    SDL_Quit();
    g_object_unref(app);
    return status;
}

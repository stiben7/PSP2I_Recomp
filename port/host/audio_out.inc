/* The game's sound channels to the speaker, #included by sdl_main.c.
 * One device at 48 kHz: Android gives its fast path only at the device's own rate (at 44.1 kHz the
 * system alone added about 130 ms). Each channel keeps a small reserve queued so a late block does
 * not leave a hole, and plays up to 1% faster or slower to hold that reserve, so sound neither falls
 * behind the picture nor runs dry. */
#define AUDIO_CHANNELS 8
#define AUDIO_RESERVE  1323             /* 30 ms at 44.1 kHz */
#define AUDIO_WIPE     (44100 / 4)
static SDL_AudioStream *g_stream[AUDIO_CHANNELS];
static float g_master = 1.0f;
static SDL_AudioDeviceID g_adev;
static struct { uint64_t end_ns; float level, ratio; int on; } g_ach[AUDIO_CHANNELS];
static uint64_t n_au_blocks, n_au_dry, n_au_wiped, n_au_level, n_au_dry_total;
static uint32_t n_au_max;

static int audio_open(int ch) {
    const SDL_AudioSpec src = { SDL_AUDIO_S16LE, 2, 44100 };
    if (!g_adev) {
        const SDL_AudioSpec dev = { SDL_AUDIO_S16LE, 2, 48000 };
        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "480");
        g_adev = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &dev);
        if (!g_adev) { fprintf(stderr, "audio: %s\n", SDL_GetError()); return 0; }
        SDL_AudioSpec got; int frames = 0;
        if (SDL_GetAudioDeviceFormat(g_adev, &got, &frames))
            fprintf(stderr, "audio: device at %d Hz, %d frames at a time\n", got.freq, frames);
    }
    SDL_AudioStream *s = SDL_CreateAudioStream(&src, NULL);
    if (!s) { fprintf(stderr, "audio: %s\n", SDL_GetError()); return 0; }
    SDL_SetAudioStreamGain(s, g_master);
    if (!SDL_BindAudioStream(g_adev, s)) { fprintf(stderr, "audio: %s\n", SDL_GetError()); SDL_DestroyAudioStream(s); return 0; }
    g_ach[ch].ratio = 1.0f;
    g_stream[ch] = s;
    return 1;
}

static void audio_sink(int ch, const int16_t *pcm, uint32_t frames) {
    static const int16_t quiet[AUDIO_RESERVE * 2];
    if (ch < 0 || ch >= AUDIO_CHANNELS) return;
    if (!g_stream[ch] && !audio_open(ch)) return;
    SDL_AudioStream *s = g_stream[ch];
    const uint64_t now = SDL_GetTicksNS();
    int q = SDL_GetAudioStreamQueued(s) / 4;
    if (q > AUDIO_WIPE) { SDL_ClearAudioStream(s); q = 0; n_au_wiped++; g_ach[ch].on = 0; }
    if (q <= 0) {
        /* ran dry while the channel was playing, or the channel starts */
        if (g_ach[ch].on && now < g_ach[ch].end_ns + 100000000ull) { n_au_dry++; n_au_dry_total++; }
        SDL_PutAudioStreamData(s, quiet, sizeof quiet);
        q = AUDIO_RESERVE;
        g_ach[ch].level = (float)AUDIO_RESERVE;
    }
    g_ach[ch].on = 1;
    g_ach[ch].level += ((float)q - g_ach[ch].level) / 16.0f;
    float r = 1.0f + (g_ach[ch].level - (float)AUDIO_RESERVE) / 44100.0f * 0.25f;
    r = r > 1.01f ? 1.01f : r < 0.99f ? 0.99f : r;
    if (SDL_fabsf(r - g_ach[ch].ratio) > 0.0005f) { SDL_SetAudioStreamFrequencyRatio(s, r); g_ach[ch].ratio = r; }
    SDL_PutAudioStreamData(s, pcm, (int)(frames * 4));
    g_ach[ch].end_ns = now + (uint64_t)(q + (int)frames) * 1000000000ull / 44100u;
    n_au_blocks++;
    n_au_level += (uint64_t)q;
    if ((uint32_t)q > n_au_max) n_au_max = (uint32_t)q;
}

static void audio_report(FILE *out) {
    if (!n_au_blocks) return;
    fprintf(out, "  audio               %llu blocks, %.0f ms waiting before each (at most %.0f), %llu ran dry, %llu wiped\n",
            (unsigned long long)n_au_blocks, (double)n_au_level / (double)n_au_blocks / 44.1, (double)n_au_max / 44.1,
            (unsigned long long)n_au_dry, (unsigned long long)n_au_wiped);
    n_au_blocks = n_au_level = n_au_dry = n_au_wiped = 0; n_au_max = 0;
}

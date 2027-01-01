// Sounds: read from the program's own file when first heard, kept while there is room, played by the DS's sixteen channels.
#include "platform/nds/nds_game.h"
#include <calico/nds/env.h>
#include <filesystem.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/audio/sound.h"
#include "platform/sys.h"

int g_ndsVolume = 10;      // 0 to 10
int g_ndsSoundsPlayed = 0;

namespace {
struct Entry { char name[24]; unsigned int offset, bytes, rate; };
enum { CHANNELS = 16, CACHE_BYTES = 1100 * 1024, MAX_SAME = 4 };
struct Voice { int entry; float volume; bool loop; unsigned int from, till; };

FILE* s_file;
Entry* s_index;
void** s_clip;
unsigned int* s_used;
int s_count;
unsigned int s_cached, s_clock;
Voice s_voice[CHANNELS];

bool busy(const Voice& v, unsigned int now) { return v.entry >= 0 && (v.loop || (int)(now - v.till) < 0); }

bool dropOldest() {
    const unsigned int now = sysTimeUs();
    int old = -1;
    for (int i = 0; i < s_count; i++) {
        if (!s_clip[i] || (old >= 0 && s_used[i] >= s_used[old])) continue;
        bool heard = false;
        for (const Voice& v : s_voice) heard |= v.entry == i && busy(v, now);
        if (!heard) old = i;
    }
    if (old < 0) return false;
    free(s_clip[old]);
    s_clip[old] = 0;
    s_cached -= s_index[old].bytes;
    return true;
}

const void* clip(int i) {
    s_used[i] = ++s_clock;
    if (s_clip[i]) return s_clip[i];
    const unsigned int bytes = s_index[i].bytes;
    // The world comes first: with little memory left the sounds make do with what they have.
    while (s_cached + bytes > CACHE_BYTES || sysFreeMem() < 900 * 1024 + bytes) if (!dropOldest()) return 0;
    void* p = memalign(32, (bytes + 31) & ~31u);
    if (!p) return 0;
    if (fseek(s_file, s_index[i].offset, SEEK_SET) != 0 || fread(p, 1, bytes, s_file) != bytes) { free(p); return 0; }
    DC_FlushRange(p, bytes);
    s_cached += bytes;
    return s_clip[i] = p;
}

int find(const char* name) {
    int lo = 0, hi = s_count;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (strncmp(s_index[mid].name, name, 24) < 0) lo = mid + 1; else hi = mid;
    }
    return lo < s_count && !strncmp(s_index[lo].name, name, 24) ? lo : -1;
}

unsigned int loud(float v) { return (unsigned int)((v > 1.0f ? 1.0f : v) * g_ndsVolume * 0.1f * 2047.0f); }
unsigned int hertz(int e, float pitch) {
    pitch = pitch < 0.1f ? 0.1f : pitch > 4.0f ? 4.0f : pitch;
    return (unsigned int)(s_index[e].rate * pitch);
}

void start(int e, float volume, float pitch, bool loop) {
    const unsigned int now = sysTimeUs();
    int ch = -1;
    for (int i = 0; i < CHANNELS && ch < 0; i++) if (!busy(s_voice[i], now)) ch = i;
    if (ch < 0) return;
    const void* p = clip(e);
    if (!p) return;
    const unsigned int hz = hertz(e, pitch), words = s_index[e].bytes / 4;
    // The first word is where the decoder starts from: a loop goes back to the one after it.
    soundPreparePcm(ch | SOUND_START, loud(volume), 64, soundTimerFromHz(hz), loop ? SoundMode_Repeat : SoundMode_OneShot,
                    SoundFmt_ImaAdpcm, p, 1, words - 1);
    const unsigned int after = sysTimeUs();
    s_voice[ch] = { e, volume, loop, after, after + (unsigned int)((words - 1) * 8ull * 1000000 / hz) + 30000 };
    g_ndsSoundsPlayed++;
}
}

bool ndsSoundInit(const char* folder) {
    for (Voice& v : s_voice) v.entry = -1;
    soundInit();
    char own[64];
    siprintf(own, "%s/sounds.bin", folder);
    // Without the program's own path the DS would be asked for a game card, and wait for it for ever.
    const EnvNdsArgvHeader* a = g_envNdsArgvHeader;
#if defined(NDS_FAKE_TWL)
    static char* fake[2] = { (char*)"fat:/test.nds", 0 };
    *g_envNdsArgvHeader = { ENV_NDS_ARGV_MAGIC, fake[0], 14, 1, fake, fake + 1, 0 };
#endif
    if (a->magic == ENV_NDS_ARGV_MAGIC && a->argc > 0 && a->argv[0] && nitroFSInit(0)) s_file = fopen("nitro:/sounds.bin", "rb");
    if (!s_file) s_file = fopen(own, "rb");
    if (!s_file) return false;
    unsigned int head[2];
    if (fread(head, 8, 1, s_file) != 1 || head[0] != 0x444E534E || head[1] > 2000) { fclose(s_file); s_file = 0; return false; }
    const int n = head[1];
    s_index = (Entry*)malloc(n * sizeof(Entry));
    s_clip = (void**)calloc(n, sizeof(void*));
    s_used = (unsigned int*)calloc(n, sizeof(unsigned int));
    if (!s_index || !s_clip || !s_used || fread(s_index, sizeof(Entry), n, s_file) != (size_t)n) return false;
    setvbuf(s_file, 0, _IONBF, 0);
    soundPowerOn();
    soundSetMixerVolume(127);
    s_count = n;
    return true;
}

void soundPlay(const char* name, float volume, float pitch, int) {
    if (netServing()) { if (name) netSoundHere(name, volume, pitch); return; }
    if (!s_count || !name || !name[0] || volume <= 0.0f || !g_ndsVolume) return;
    const int first = find(name);
    if (first < 0) return;
    int n = 1;
    while (first + n < s_count && !strncmp(s_index[first + n].name, name, 24)) n++;
    const unsigned int now = sysTimeUs();
    int same = 0;
    for (const Voice& v : s_voice) if (v.entry >= first && v.entry < first + n && busy(v, now)) {
        // Cave noises are long and one is enough; the others only must not pile up.
        if (++same >= MAX_SAME || !strcmp(name, "ambient.cave") || now - v.from < 25000) return;
    }
    start(first + (n > 1 ? rand() % n : 0), volume, pitch, false);
}

void soundLoop(const char* name, float volume, float pitch) {
    if (netServing()) return;
    const int e = s_count ? find(name) : -1;
    if (e < 0) return;
    for (int i = 0; i < CHANNELS; i++) {
        Voice& v = s_voice[i];
        if (v.entry != e || !v.loop) continue;
        if (volume <= 0.0f) { soundStop(1u << i); v.entry = -1; return; }
        if (v.volume != volume) { v.volume = volume; soundChSetVolume(i, loud(volume)); }
        soundChSetTimer(i, soundTimerFromHz(hertz(e, pitch)));
        return;
    }
    if (volume > 0.0f) start(e, volume, pitch, true);
}

void soundStopAll() {
    soundStop(0xFFFF);
    for (Voice& v : s_voice) v.entry = -1;
}
void soundStopWorld() { soundStopAll(); }
void soundPlayRecord(int, float, float, float) {}

float soundAttenuate(float distSq, float volume) {
    const float reach = volume > 1.0f ? 16.0f * volume : 16.0f;
    if (distSq >= reach * reach) return 0.0f;
    const float v = volume * (1.1f - sqrtf(distSq) / 20.0f);
    return v <= 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

void uiSound(int sfx) { soundPlay(sfx == UI_SFX_CRAFT ? "random.pop" : "random.click", 0.6f, 1.0f); }

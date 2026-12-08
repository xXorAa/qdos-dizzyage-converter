#include "audio.h"

#include <qdos.h>
#include <string.h>

/* The Q-Sound firmware installs its machine-code entry in the system variables. */
#define SYS_QSOUND 0x164

extern int diz_qsound_write(unsigned long entry, const unsigned char *registers);

static void play_beep(int pitch, int last_pitch, int interval, int duration, int step)
{
    /* Eight byte-wide IPC arguments, followed by a zero-length reply. */
    static unsigned char command[] = {10, 8, 0, 0, 0xaa, 0xaa, 0, 0, 0, 0, 0, 0, 0, 0, 0};

    command[6] = step < 0 ? last_pitch : pitch;
    command[7] = step < 0 ? pitch : last_pitch;
    command[8] = interval & 255;
    command[9] = interval >> 8;
    command[10] = duration & 255;
    command[11] = duration >> 8;
    command[12] = (step & 15) << 4;
    mt_ipcom(command);
}

static void beep_stop(void)
{
    static unsigned char command[] = {11, 0, 0, 0, 0, 0, 0};
    mt_ipcom(command);
}

enum effect { CONFIRM, LAND, FALL, COIN, HURT, JUMP, DROP };

static const struct {
    unsigned char pitch, end_pitch, ticks;
    signed char step;
    unsigned short period;
    unsigned char noise;
} effects[] = {
    {48, 34, 7, -1, 180, 0},
    {150, 170, 4, 2, 620, 12},
    {44, 138, 18, 3, 240, 15},
    {37, 23, 7, -1, 120, 0},
    {82, 95, 6, 2, 320, 9},
    {100, 46, 8, -2, 380, 0},
    {115, 148, 5, 3, 430, 18}
};

/* AY arrangements. Periods are for the Q-Sound firmware's normal clock. */
static const unsigned short notes[] = {
    0, 424, 378, 336, 317, 283, 252, 224, 212, 189, 168, 159, 141, 126,
    112, 106
};
static const unsigned char title[] = {
    8, 10, 12, 10, 9, 7, 5, 0, 6, 8, 11, 8, 7, 5, 3, 0
};
static const unsigned char game[] = {
    5, 8, 10, 8, 6, 9, 11, 9, 7, 10, 12, 10, 8, 7, 5, 0
};
static const unsigned char bass[] = {1, 1, 2, 2, 3, 3, 2, 1};

static void tone(unsigned char *registers, int channel, int period, int volume)
{
    registers[2 * channel] = period & 255;
    registers[2 * channel + 1] = (period >> 8) & 15;
    registers[8 + channel] = volume;
    registers[7] &= ~(1 << channel);
}

void diz_audio_init(struct diz_audio *audio)
{
    char *system = NULL;
    long version;

    memset(audio, 0, sizeof(*audio));
    mt_inf(&system, &version);
    if (system) {
        unsigned long entry = *(const unsigned long *)(system + SYS_QSOUND);
        if (entry >= 0x4000UL && entry < 0x1000000UL && !(entry & 1))
            audio->qsound = entry;
    }
    memset(audio->last_registers, 0xff, sizeof(audio->last_registers));
    audio->music = -1;
    audio->effect = -1;
    audio->music_volume = 70;
    audio->sample_volume = 80;
}

void diz_audio_tick(struct diz_audio *audio, int ticks)
{
    unsigned char registers[14];
    int note, step, volume, period;

    if (!audio)
        return;
    if (audio->effect >= 0) {
        audio->effect_tick += ticks;
        if (audio->effect_tick >= audio->effect_length)
            audio->effect = -1;
    }
    if (audio->music >= 0)
        audio->music_tick += ticks;
    if (!audio->qsound)
        return;

    memset(registers, 0, sizeof(registers));
    registers[7] = 0x3f;
    if (audio->music >= 0 && audio->music_volume > 0) {
        step = (audio->music_tick / 8) & 15;
        note = audio->music == 1 ? title[step] : game[(step + 4 * (audio->music & 3)) & 15];
        volume = (audio->music_volume * 10 + 99) / 100;
        if (note && audio->music_tick % 8 < 7)
            tone(registers, 0, notes[note], volume);
        tone(registers, 1, notes[bass[step / 2]] * 2, (volume + 1) / 2);
    }
    if (audio->effect >= 0 && audio->sample_volume > 0) {
        int effect = audio->effect;
        volume = (audio->sample_volume * 13 + 99) / 100;
        period = effects[effect].period + effects[effect].step * audio->effect_tick * 6;
        tone(registers, 2, period, volume);
        if (effects[effect].noise) {
            registers[6] = effects[effect].noise;
            registers[7] &= ~(1 << 5);
        }
    }
    if (memcmp(registers, audio->last_registers, sizeof(registers))) {
        diz_qsound_write(audio->qsound, registers);
        memcpy(audio->last_registers, registers, sizeof(registers));
    }
}

int diz_audio_sample(struct diz_audio *audio, int sample)
{
    int effect;

    if (!audio || sample < 0 || audio->sample_volume == 0)
        return -1;
    switch (sample) {
    case 2: case 42: effect = LAND; break;
    case 3: effect = FALL; break;
    case 5: case 40: effect = COIN; break;
    case 6: effect = HURT; break;
    case 7: case 41: effect = JUMP; break;
    case 43: effect = DROP; break;
    default: effect = CONFIRM; break;
    }
    audio->effect = effect;
    audio->effect_tick = 0;
    audio->effect_length = effects[effect].ticks;
    if (audio->qsound)
        diz_audio_tick(audio, 0);
    else
        play_beep(effects[effect].pitch, effects[effect].end_pitch, 48,
             audio->effect_length * 458, effects[effect].step);
    return 0;
}

void diz_audio_stop_sample(struct diz_audio *audio)
{
    if (!audio)
        return;
    if (!audio->qsound && audio->effect >= 0)
        beep_stop();
    audio->effect = -1;
    diz_audio_tick(audio, 0);
}

void diz_audio_music(struct diz_audio *audio, int track, int position)
{
    if (!audio)
        return;
    audio->music = track;
    audio->music_tick = position > 0 ? (unsigned int)position : 0;
    diz_audio_tick(audio, 0);
}

void diz_audio_stop(struct diz_audio *audio)
{
    audio->music = -1;
    diz_audio_stop_sample(audio);
}

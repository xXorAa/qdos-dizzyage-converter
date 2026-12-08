#ifndef DIZZY_QDOS_AUDIO_H
#define DIZZY_QDOS_AUDIO_H

struct diz_audio {
    unsigned long qsound;
    int music, music_volume, sample_volume;
    unsigned int music_tick;
    int effect, effect_tick, effect_length;
    unsigned char last_registers[14];
};

void diz_audio_init(struct diz_audio *audio);
void diz_audio_tick(struct diz_audio *audio, int ticks);
void diz_audio_stop(struct diz_audio *audio);
void diz_audio_stop_sample(struct diz_audio *audio);
int diz_audio_sample(struct diz_audio *audio, int sample);
void diz_audio_music(struct diz_audio *audio, int track, int position);

#endif

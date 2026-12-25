/* Native FMOD/Bink mixer: one 48 kHz stereo PCM16 AAudio stream. */
#ifndef SS_AUDIO_H
#define SS_AUDIO_H
#include <stdint.h>
#include <pthread.h>
#define SS_AUDIO_RATE 48000u
#define SS_AUDIO_BLOCK 480u
extern pthread_mutex_t ss_audio_mutex;
void ss_audio_start(void);
int ss_fmod_produce(void);
int ss_fmod_needs_produce(void);
uint32_t ss_audio_mixer_rate(void);
uint32_t ss_audio_software_channels(uint32_t requested);
void void_machine_audio_priority(void);
void ss_fmod_mix(int32_t *out, uint32_t frames);
void ss_bink_mix(int32_t *out, uint32_t frames);
void ss_fmod_description(void);
void ss_bink_open_sound(void);
int ss_audio_entry(uint32_t va);
#endif

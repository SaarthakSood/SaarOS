#pragma once
#include <stdint.h>
#include <stdbool.h>

bool audio_init(void);
bool audio_ready(void);
bool audio_set_volume(uint8_t percent); /* 0..100 */
int  audio_get_volume(void);            /* 0..100 or -1 if no hardware */
bool audio_play_pcm(const int16_t *stereo_samples, uint32_t frame_count, uint32_t sample_rate);
bool audio_beep(uint32_t freq_hz, uint32_t ms);

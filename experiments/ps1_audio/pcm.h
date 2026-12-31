/* SPDX-License-Identifier: MIT. Bounded, read-only PS1 process sampler. */
#ifndef PS1_AUDIO_PCM_H
#define PS1_AUDIO_PCM_H
#include <stdint.h>
#ifdef CRT_PS1_AUDIO_STOCK_SESSION
#define PS1_AUDIO_BASE "/dev_hdd0/tmp/crt_ps1_audio_session"
#define PS1_AUDIO_READY PS1_AUDIO_BASE ".v1.ready"
#define PS1_AUDIO_START "ps1_audio_stock_session_v1"
#define PS1_AUDIO_MODULE "crt_audio_session"
#else
#define PS1_AUDIO_BASE "/dev_hdd0/tmp/crt_ps1_audio"
#define PS1_AUDIO_READY PS1_AUDIO_BASE ".v2.ready"
#define PS1_AUDIO_START "ps1_audio_control_v2"
#define PS1_AUDIO_MODULE "crt_ps1_audio"
#endif
/* Writes at most 64 independent ring snapshots to a sequence-specific HDD
 * diagnostic file. No input recording, process hooks or memory writes. */
int ps1_pcm_collect(unsigned sequence);
#endif

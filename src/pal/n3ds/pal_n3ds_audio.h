/*
 * pal_n3ds_audio.h — the DSP service, which effects, music and movies share.
 *
 * Provenance: original.
 */
#ifndef TNP_PAL_N3DS_AUDIO_H
#define TNP_PAL_N3DS_AUDIO_H

/* The movie player's hold on the service: 1 = it is up, with the mixer on channel 0 and
 * every other channel free, until the matching release. */
int  N3dsAudio_MovieHold(void);
void N3dsAudio_MovieRelease(void);
/* The CD's tracks have one of their own (pal_n3ds_music.c). */
int  N3dsAudio_MusicHold(void);
void N3dsAudio_MusicRelease(void);

/* pal_n3ds.c: 1 when threads may run on the system's core. */
extern int N3ds_SecondCore;

#endif /* TNP_PAL_N3DS_AUDIO_H */

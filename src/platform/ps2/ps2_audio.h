#ifndef RV_PS2_AUDIO_H
#define RV_PS2_AUDIO_H

#include "common/rv_types.h"

bool ps2_audio_init(void);
void ps2_audio_shutdown(void);

/* Call once per 60 Hz frame with engine RPM [0..1], driving active flag */
void ps2_audio_update(float rpm_norm, bool engine_active);

/* Trigger one-shot SFX */
void ps2_audio_play_crash(float strength_0_to_1);
void ps2_audio_play_beep(float freq_hz, float duration_sec);

bool ps2_audio_is_ready(void);

#endif /* RV_PS2_AUDIO_H */

#ifndef SS_AUDIO_COMPAT_H
#define SS_AUDIO_COMPAT_H

#include <aaudio/AAudio.h>
#include <dlfcn.h>

static inline void aaudio_game_attributes(AAudioStreamBuilder *builder, aaudio_content_type_t content)
{
    /* Stream attributes arrived after Android 8's initial AAudio API. */
    void (*set_usage)(AAudioStreamBuilder *, aaudio_usage_t) = dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setUsage");
    void (*set_content)(AAudioStreamBuilder *, aaudio_content_type_t) = dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setContentType");
    if (set_usage) set_usage(builder, AAUDIO_USAGE_GAME);
    if (set_content) set_content(builder, content);
}

static inline void aaudio_game_channels(AAudioStreamBuilder *builder, int channels)
{
    AAudioStreamBuilder_setChannelCount(builder, channels);
    /* NDK AAudio.h: channel masks and both spatialization setters are API 32. */
    void (*set_mask)(AAudioStreamBuilder *, aaudio_channel_mask_t) = dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setChannelMask");
    void (*set_behavior)(AAudioStreamBuilder *, aaudio_spatialization_behavior_t) = dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setSpatializationBehavior");
    void (*set_spatialized)(AAudioStreamBuilder *, bool) = dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setIsContentSpatialized");
    if (set_mask) set_mask(builder, channels == 6 ? AAUDIO_CHANNEL_5POINT1 : AAUDIO_CHANNEL_STEREO);
    if (set_behavior) set_behavior(builder, AAUDIO_SPATIALIZATION_BEHAVIOR_NEVER);
    if (set_spatialized) set_spatialized(builder, false);
}

#endif

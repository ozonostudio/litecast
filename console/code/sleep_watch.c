#include "sleep_watch.h"

bool sleep_watch(SleepWatch *watch, uint32_t state, bool sound, uint32_t now_ms) {
    if (!watch->known || state != watch->state) {
        watch->known = true;
        watch->state = state;
        watch->since_ms = now_ms;
    }
    if (state >= 32)
        return false;
    if (sound && now_ms - watch->since_ms >= SLEEP_LEARN_MS)
        watch->awake |= 1u << state;
    return watch->awake && !(watch->awake & 1u << state);
}

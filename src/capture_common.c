#include "capture.h"

#include <stddef.h>
#include <string.h>

const ha_capture *capture_by_name(const char *name)
{
#ifdef HA_HAVE_GLINT
    if (!strcmp(name, "glint")) return &ha_capture_glint;
#endif
#ifdef HA_HAVE_DECODER
    if (!strcmp(name, "file")) return &ha_capture_file;
#endif
    if (!strcmp(name, "test")) return &ha_capture_test;
    return NULL;
}

int h264_has_idr(const uint8_t *data, size_t len)
{
    for (size_t i = 0; i + 3 < len; i++) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            if ((data[i + 3] & 0x1f) == 5) return 1;
            i += 2;
        }
    }
    return 0;
}

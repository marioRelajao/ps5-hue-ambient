/*
 * "120 Hz Output" handling, adapted from Glint's main.c (GPL-3.0,
 * https://github.com/MiladRTX/Glint). The console encoder stops for good when
 * a game switches the output to 120 Hz, so the setting is turned off while
 * the payload runs and restored when it stops. The original value is kept in
 * a file so a payload that was killed is undone by the next clean stop.
 */
#include "hfr.h"
#include "log.h"

#include <stdio.h>

#ifdef HA_PS5
int sceRegMgrGetInt(long key, int *val) __attribute__((weak));
int sceRegMgrSetInt(long key, int val) __attribute__((weak));

/* Settings > Screen and Video > Video Output > 120 Hz Output: 0 = Auto/On, 1 = Off. */
#define REG_VIDEOOUT_HFR 0x0a240000L
#define HFR_OFF          1
#define HFR_RESTORE_FILE HA_DATA_DIR "/hfr_restore"

static int saved_read(int *value)
{
    FILE *f = fopen(HFR_RESTORE_FILE, "r");
    if (!f) return -1;
    int ok = fscanf(f, "%d", value) == 1;
    fclose(f);
    return ok ? 0 : -1;
}

void hfr_off(void)
{
    if (!sceRegMgrGetInt || !sceRegMgrSetInt) return;
    int value = -1;
    if (sceRegMgrGetInt(REG_VIDEOOUT_HFR, &value) != 0 || value == HFR_OFF) return;
    int saved;
    if (saved_read(&saved) != 0) {
        FILE *f = fopen(HFR_RESTORE_FILE, "w");
        if (f) { fprintf(f, "%d\n", value); fclose(f); }
    }
    if (sceRegMgrSetInt(REG_VIDEOOUT_HFR, HFR_OFF) == 0)
        ha_notify("Hue Ambient turned 120 Hz Output off while it runs.");
}

void hfr_restore(void)
{
    int saved;
    if (!sceRegMgrSetInt || saved_read(&saved) != 0) return;
    if (sceRegMgrSetInt(REG_VIDEOOUT_HFR, saved) == 0) remove(HFR_RESTORE_FILE);
}
#else
void hfr_off(void) {}
void hfr_restore(void) {}
#endif

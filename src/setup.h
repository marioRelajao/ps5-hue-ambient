#ifndef HA_SETUP_H
#define HA_SETUP_H

#include <stddef.h>
#include <stdint.h>

#include "config.h"

/*
 * Everything that used to need a PC, done on the console:
 *
 *   - find the bridge by scanning the local network for something that
 *     answers like a Hue bridge (GET /api/0/config over HTTPS);
 *   - pair: ask (by notification) for the link button, get an application
 *     key and the entertainment client key;
 *   - pick the entertainment area and read its channel positions;
 *   - save what it learned into config.ini, leaving other lines alone.
 *
 * The bridge's certificate is pinned the first time it is found (trust on
 * first use, like SSH). Later, when the bridge's IP changes, only a device
 * with the same certificate is accepted as the bridge.
 */

/*
 * Makes sure cfg has a reachable, paired bridge and an area, and loads the
 * area's channel positions from the bridge. Saves any change to config_path.
 * 0 on success; -1 when it cannot continue (the user has been notified).
 */
int setup_bridge(ha_config *cfg, const char *config_path);

/*
 * The paired bridge stopped answering: look for it again by its pinned
 * certificate (or bridge id) and save the new address. 1 if found at a new
 * address, 0 if not found.
 */
int setup_rediscover(ha_config *cfg, const char *config_path);

/* 1 once HA_DATA_DIR/stop exists (and removes it). */
int ha_stop_requested(void);

#endif

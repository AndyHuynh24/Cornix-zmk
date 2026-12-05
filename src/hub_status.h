#pragma once
#include <stdint.h>

/* message kinds, packed in the top byte of param1 */
#define HUB_ST_LAYER   1   /* param1 = kind | c0 c1 c2, param2 = c3 c4 c5 c6 (layer name, max 7 chars) */
#define HUB_ST_BATT_L  2   /* param2 = left-half battery %                                      */
#define HUB_ST_BATT_P  3   /* param1 low byte = follower slot, param2 = its battery %           */
#define HUB_ST_BT      4   /* param1 low byte = profile index, param2 = 1 if connected          */

#define HUB_ST_KIND(p1) ((uint8_t)((p1) >> 24))

#define HUB_ST_BEHAVIOR_NAME "hub_stat"   /* must match the devicetree node name, max 8 chars */

/* hub side: called by the behavior when a message arrives */
void hub_screen_on_message(uint32_t param1, uint32_t param2);

/* Ball speeds, set with the keyboard's left knob and sent to the ball in the layer broadcast (one byte
 * each, in steps). Knob alone = cursor, in CPI: BALL_CPI_BASE = the speed tuned in the overlay.
 * Scroll speed key + knob = scrolling, in percent: 100 = the speed tuned in the overlay. */
#pragma once

#define BALL_CPI_BASE 800
#define BALL_CPI_STEP 50
#define BALL_CPI_MIN 400
#define BALL_CPI_MAX 1600

#define BALL_SCROLL_BASE 100
#define BALL_SCROLL_STEP 10
#define BALL_SCROLL_MIN 20
#define BALL_SCROLL_MAX 300

/* keyboard side (layer_beacon.c): steps up (+) or down (-) */
void ball_cpi_step(int steps);
void ball_scroll_step(int steps);

/* ball side (hub_cpi.c) */
int hub_cpi_get(void);
void hub_cpi_set(int cpi);
int hub_scroll_get(void);
void hub_scroll_set(int percent);

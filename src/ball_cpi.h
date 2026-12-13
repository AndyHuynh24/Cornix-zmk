/* Ball sensitivity, set with the keyboard's left knob and sent to the ball in the layer broadcast
 * (one byte, in steps of BALL_CPI_STEP). BALL_CPI_BASE = the speed tuned in the overlay. */
#pragma once

#define BALL_CPI_BASE 800
#define BALL_CPI_STEP 50
#define BALL_CPI_MIN 400
#define BALL_CPI_MAX 1600

/* keyboard side (layer_beacon.c): steps up (+) or down (-) */
void ball_cpi_step(int steps);

/* ball side (hub_cpi.c) */
int hub_cpi_get(void);
void hub_cpi_set(int cpi);

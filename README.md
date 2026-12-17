# Cornix + Cornix Ball - ZMK firmware

The keyboard (Cornix) and the trackball hub ("ESH's Bóng") are two separate Bluetooth devices.
The keyboard works on its own; the ball goes straight to the computer.
The left half broadcasts its layer and both halves' battery levels; the hub listens (no pairing
between them) to show them on its screen and to switch the ball into scroll / tabs / desktop mode.

Cornix boards come from hitsmaxft/zmk-keyboard-cornix (ZMK main, Zephyr 4.1).

## Build
Every push to GitHub builds the firmware (Actions tab). Download the **firmware** artifact.

| File | Flash onto |
|---|---|
| `hub_standalone.uf2` | trackball hub (XIAO nRF52840) |
| `cornix_left_solo.uf2` | Cornix left half |
| `cornix_right.uf2` | Cornix right half |
| `hub_reset.uf2` / `cornix_reset.uf2` | clear Bluetooth pairings (flash, then the real firmware) |

Flash: plug in USB, double-tap reset, drag the `.uf2` onto the drive that appears.
Pair **"ESHHHH"** (keyboard) and **"ESH's Bóng"** (ball) on the computer. Mac setup: mac/README.md.

## Keys (config/cornix_left.keymap)
Mac is the default; SETTING (hold left inner thumb) + V toggles WINDOWS (Cmd -> Ctrl, Control -> Win).

| Hold | Then | Ball does |
|---|---|---|
| left middle thumb (CONTROL) | + A | scroll up / down or sideways, whichever way you roll more |
| left middle thumb (CONTROL) | + Q | scroll sideways only |
| left middle thumb (CONTROL) | + W | next / previous tab |
| left middle thumb (CONTROL) | + G | desktops: left/right, up = Mission Control, down = Finder |

Clicks after rolling the ball (F / D / R) need the Karabiner rule in mac/.

Scroll lock: the last small key on the right half switches the ball to scrolling only, until you press it
again (for reading). The ball's screen says SCROLL while it is on. Keeps the keyboard awake for up to 3 hours.

Click keys: the first two small keys on the right half = left click and right click, any time.

Knobs: left = scroll the page up/down, right = volume (press = mute; hold CONTROL: right = sideways scroll).
Hold SETTING (left inner thumb) and turn: left knob = ball cursor speed (400 to 1600 CPI in steps of 50,
800 = the tuned speed), right knob = ball scroll speed (20 to 300 % in steps of 10, 100 = the tuned speed).
The value shows large on the ball's screen while you turn. Limits: src/ball_cpi.h.

## Tuning (hub)
- Cursor speed / acceleration: `cpi` and `zip_accel` in boards/shields/cornix_ball/cornix_ball.overlay
- Wrong direction: `invert-x;` / `invert-y;` / `swap-xy;` there
- Sensor angle in the case: `angle-deg` of `zip_rotate` there (vertical-display case: `<74>`, sensor 16 degrees below the east arrow;
  all directions reversed = add 180; straight moves slant = nudge a few degrees; 0 = no turn)
- Mouse mode (F / D / R click) starts from table bumps / is hard to start: `start-distance` in
  boards/shields/cornix_ball_solo/cornix_ball_solo.overlay (bigger = needs a bigger first roll);
  how long it stays on after the ball stops: `hold-ms` there
- Update rate: the ball says it is a mouse (`CONFIG_BT_DEVICE_APPEARANCE=962`) so macOS allows 7.5 ms per
  update; after changing that, forget + pair the ball again
- Scroll speed: `&zip_scroll_scaler (-1) 60` in boards/shields/cornix_ball_solo/cornix_ball_solo.overlay
  (bigger 2nd number = slower; 1st number 1 or (-1) = direction)
- Scroll direction changes too easily / too hard mid-roll: `switch-percent` in config/cornix_ball_solo.keymap
- Tab / desktop swipes too touchy: raise `stroke-size` in config/cornix_ball_solo.keymap
- Battery refresh on the hub screen: `CONFIG_ZMK_LAYER_BEACON_BATT_SEC` in config/cornix_left.conf
- Deep sleep: `CONFIG_ZMK_IDLE_SLEEP_TIMEOUT` (ms, 900000 = 15 min) in boards/shields/cornix_ball/cornix_ball.conf,
  config/cornix_left.conf and config/cornix_right.conf. Wake the ball by rolling it, each half by a key on that half
- Screen brightness: `CONFIG_SSD1306_DEFAULT_CONTRAST` (0-255) in boards/shields/cornix_ball/cornix_ball.conf
- Screen upside down: change `CONFIG_ZMK_HUB_SCREEN_ROTATION` between 90 and 270 in
  boards/shields/cornix_ball_solo/cornix_ball_solo.conf

## Hub screen
Upright (portrait, 64 x 128), turned in software (src/hub_screen.c):

      SCROLL       keyboard's layer, largest font that fits
    ----------
    BT1        o   dot filled = connected
    800 CPI
    LEFT     82%
    [=======   ]
    RIGHT    79%
    [=======   ]
    BALL     64%
    [=====     ]

LEFT / RIGHT = keyboard halves (from the broadcast, "--" if the keyboard isn't heard for 2 min), BALL = hub.

## Hub macropad (5 keys)
Choc V2, charlieplexed on 3 wires with one 1N4001/1N4007 diode per key (band toward the sense wire):
A = white = D5, B = red = D0, C = black = D4. K1 = A->B, K2 = B->A, K3 = A->C, K4 = C->A, K5 = B->C (left to right).
They send F13-F17 on every layer (config/cornix_ball_solo.keymap), to remap in Karabiner.

## Hub pins
SDIO D9 · SCLK D6 · nCS D3 · MOTION D2 · OLED SCL D7 · SDA D8 · macropad D5 D0 D4 · free: D1 D10

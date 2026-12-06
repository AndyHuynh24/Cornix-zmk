# Cornix + Cornix Ball - ZMK firmware (add-on mode)

The Cornix left half is always the main controller. The trackball hub is an optional extra "half":
switch it on and the ball works, leave it at home and the keyboard works exactly the same.
No mode switching, no re-flashing.

Cornix boards come from hitsmaxft/zmk-keyboard-cornix (ZMK main, Zephyr 4.1).

## Build (no install)
1. Push this folder to a new GitHub repo.
2. **Actions** tab -> the build runs by itself.
3. Download the **firmware** artifact and unzip.

## Flash (once)
1. **Back up first**: download your current Cornix firmware zip from Jezail Funder (your way back to Vial).
2. Hub (XIAO): USB-C in, double-tap reset -> drag `hub_reset.uf2`, then double-tap again -> `hub_addon.uf2`.
3. Each Cornix half: enter its UF2 bootloader (double-press reset), drag `cornix_reset.uf2`,
   then `cornix_left.uf2` on the left half and `cornix_right.uf2` on the right half.
   (Cornix ZMK builds use the no-SoftDevice layout - no SoftDevice restore needed on current boards.
   If a half won't take it, see bootloader/README.md in hitsmaxft/zmk-keyboard-cornix.)
4. Switch all three on near each other. The halves and the hub find each other by themselves.
5. Pair **"ESHHHH"** on your computer (the hub never pairs with the computer itself).

## Keys (config/cornix_ball_central.keymap)
Esh's Corne keymap (An0nymous777/zmk-config-eshcorne) moved over 1:1 - same 3 rows + 6 thumbs.
Layers: BASE, CONTROL, NUMBER, NUMPAD, SETTING, MAC, GAME + MOUSE (with SCROLL / TABS helpers).

| Hold | Then | Ball does |
|---|---|---|
| right-most thumb (was R-Alt) | | **MOUSE** - roll with the left hand; J = left, K = right, L = middle click |
| right-most thumb | + H | **SCROLL** |
| right-most thumb | + Y | **TABS** - roll right = next tab, left = previous |

R-Alt is still on the CONTROL / NUMBER / NUMPAD / SETTING layers (same spot).
Cornix-only keys: the 2 encoder presses keep Caps / Mute, the 6 small bottom keys are unused.

## Tuning
- Cursor speed: `cpi = <800>;` in boards/shields/cornix_ball/cornix_ball.overlay
- Wrong direction: uncomment `invert-x;` / `invert-y;` / `swap-xy;` there
- Scroll speed: `&zip_scroll_scaler 1 12` in the keymap (bigger 2nd number = slower)
- Scroll goes the wrong way: add `&zip_scroll_transform INPUT_TRANSFORM_Y_INVERT` after the scaler
  (and `#include <dt-bindings/zmk/input_transform.h>`)
- Tab switching too touchy: raise `stroke-size = <250>;`
- Screen upside down: delete `segment-remap;` and `com-invdir;`

## Hub screen
The left half sends its current layer, left/right battery and Bluetooth profile to the hub
(src/hub_status_sender.c, every change + a full resend every 10 s). The hub draws:

    800 CPI                  BT1 (o)

                MOUSE                (active layer, large)

    L        82   R        79   B        64
    (=======   )  (=======   )  (=====     )   (rounded progress bars)

- Layer names come from `display-name` in the keymap (max 7 letters), so renames in ZMK Studio show up.
- "NO LINK" = the hub isn't connected to the keyboard.
- B is the hub's own battery. The keyboard works the same whether the hub is on or off.
- How it works: a tiny "hub_stat" behavior with global reach; the left half triggers it,
  ZMK delivers it to every follower half, and the hub turns it into screen updates.
  (The right half ignores it - you may see a harmless "Failed to invoke behavior" in its logs.)

## Right now: trackball on its own (no keyboard needed)
`hub_standalone.uf2` makes the hub its own Bluetooth mouse called **"ESH's Bóng"**
(the name comes from `ZMK_KEYBOARD_NAME` in `boards/shields/cornix_ball_solo/Kconfig.defconfig`).
1. Hub USB-C in, double-tap reset -> drag `hub_reset.uf2`; double-tap again -> `hub_standalone.uf2`.
2. Pair "ESH's Bóng" in your computer's Bluetooth settings. Roll the ball - the cursor moves.
3. Optional buttons on the free pins (a button, or just tap a jumper wire, to GND):
   **D0 = left click, D1 = right click, D4 = hold to scroll.**
4. Screen: CPI + Bluetooth on top, MOUSE / SCROLL in the middle, one wide battery bar.

**Always pairable, 3 computers:**
- The hub remembers **3 computers** (Bluetooth slots).
- If the paired computer is away for **15 s**, the hub moves to a free slot so another computer can pair.
  When a paired computer comes back, the hub switches to it on its own.
- All 3 slots full and a **new** computer tries to connect (while none of the 3 is connected):
  the hub forgets the **least recently used** computer and gives its slot to the new one.
  It never forgets a slot while one of the paired computers is connected.
- A computer still showing the old name (e.g. "Cornix Ball"): forget/remove the device there first,
  then pair again.

When the Cornix arrives, flash `hub_reset.uf2` then `hub_addon.uf2` (see Flash above).

## Hub pins
SDIO D9 · SCLK D6 · nCS D3 · MOTION D2 · OLED SCL D7 · SDA D8 · buttons (standalone) D0 D1 D4 · free: D5 D10

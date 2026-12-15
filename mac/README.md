# ESH's Bóng: Mac setup (Karabiner only, no other app)

Firmware: hub -> hub_standalone.uf2, left half -> cornix_left_solo.uf2, right half -> cornix_right.uf2.
Pair ESHHHH (keyboard) and ESH's Bóng (ball) as two devices.

## Karabiner-Elements (click right after rolling + ball swipe down opens Finder)
1. Complex Modifications: remove the old "ESH's Bóng" rule, then Add your own rule >
   paste esh_bong_rule.json > Save. (The old rule's S / A / G / F17 parts are gone: the
   ball does scroll / swipes itself now, and they turned a, s, g into other keys after rolling.)
2. Devices: turn ON "Modify events" for ESHHHH and ESH's Bóng (every entry).
3. Ball swipe down sends F16; the rule runs `open -a Finder` (no Spotlight typing).
4. The click keys only work on the Cornix, never on the MacBook's own keyboard. If F / D / R
   ever keep clicking while typing on the Cornix (the ball dropped out mid-roll), roll the ball
   once, or quit and reopen Karabiner-Elements.

## Mouse keys (roll the ball, Karabiner rule above)
F = left click, D = right click, R = middle click (the first two small keys on the right half click any time)
They stay on for 0.7 s after the ball stops, and every click starts the 0.7 s again (the two 700 in
esh_bong_rule.json per click key), so you can keep clicking on one spot. Needs Karabiner 15.6 or newer.

## Ball modes (hold LEFT MIDDLE thumb = CONTROL)
hold A + roll = scroll up/down | hold Q + roll = scroll sideways | hold W + roll = tabs | hold G + roll = desktops (up = Mission Control, down = Finder)

## Mac / Windows
Mac is the default. SETTING (hold left inner thumb) + V toggles WINDOWS:
Cmd -> Ctrl, Option -> Alt, Control -> Win.

/**
 * The RP2350 touch board's input, as ui.c sees it (touch-board.c).
 *
 * button.h is implemented here: the queue ui_task() reads, and
 * button_is_pressed(BUTTON_CANCEL), which is touch_ui_cancel_held() (the
 * padlock held is the knob's X held, for ui.c's lock screen).
 *
 * Two threads, one owner. A touch task polls the FT6336 every 10 ms and
 * only queues the raw samples, then wakes ui_task() with a BUTTON_NONE
 * event. Everything else runs on the UI task, because everything else
 * touches state the UI task owns: touch_ui, the shuffled PIN pad, the seed
 * flow, the panel's SPI bus, and the ui_touch_* hand-offs (ui.h).
 *
 * ui.c calls the two functions below, under LEEK_HAS_TOUCH:
 *   - touch_board_service() when ui_task() receives BUTTON_NONE: the queued
 *     samples become button events (back into the queue), PIN pad keys or
 *     seed-flow touches, and the hold fills are redrawn;
 *   - touch_board_flush(overlay) in ui_render() in place of oled_flush():
 *     the text screen as drawn, or the native PIN pad or seed flow over a
 *     PIN or seed screen (not while `overlay`, a notice drawn on top, is
 *     up), then touch_ui_on_frame() and the screen-change guards.
 */
#ifndef LEEK_RP2350_TOUCH_BOARD_H
#define LEEK_RP2350_TOUCH_BOARD_H

#include <stdbool.h>

void touch_board_service(void);

/** Bring up the FT6336 once (button_init() does it too): true if it
 *  answered. For the boot screen, before the touch task exists. */
bool touch_board_probe(void);
/** A finger on the glass right now (boot screen only: before button_init). */
bool touch_board_touched(void);

/** The board's physical Back key, held now. Weak (none) unless the board
 *  defines it; read every few touch polls from the touch task. A press is
 *  Back on a list and Cancel elsewhere, and holding it on the main menu
 *  locks, as holding the padlock does. */
bool touch_board_back_key(void);
void touch_board_flush(bool overlay);

#endif

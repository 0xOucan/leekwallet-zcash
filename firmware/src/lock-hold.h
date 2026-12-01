/**
 * The lock hold, shared by the knob path (ui.c, SCREEN_LOCK_HOLD) and the
 * touch padlock (touch-ui.c), so both lock after the same hold.
 */
#ifndef LEEK_LOCK_HOLD_H
#define LEEK_LOCK_HOLD_H

/**
 * How long BACK must be held on the home screen to lock the device.
 *
 * BACK on the home screen means "lock", and it used to mean it on a single
 * press -- the same press that leaves every other screen. One stray tap threw
 * away the session: the passphrase (which wallet_lock() zeroes), a temporary
 * seed, and the encrypted channel with it, so the user retyped a passphrase on
 * four buttons to get back where they were.
 *
 * A hold fixes that without making locking harder in the moment that matters.
 * Any hold past a few hundred milliseconds defeats an accidental press
 * outright, so the length is a matter of feel rather than of safety; three
 * seconds is deliberate without being a puzzle. The progress bar is not
 * decoration -- a hold with no feedback reads as a button that did not work,
 * and the user lets go.
 *
 * On a touch board the padlock icon is this same BACK: touching it sends
 * the CANCEL that opens SCREEN_LOCK_HOLD, and the finger staying on it is
 * the key held down (touch_ui_cancel_held()).
 *
 * Only this path holds. Auto-lock is auto-lock: it is not a press, there is no
 * accident to prevent, and nobody is there to hold anything. The host's `lock`
 * is deliberate by construction. End Temp Seed already says what it does.
 */
#define LOCK_HOLD_US 3000000

#endif /* LEEK_LOCK_HOLD_H */

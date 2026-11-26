/* The picture of the unit's analog RGB input (the TV tuner's, where a
 * rear view camera is often put) on the 193's screen, for as long as the
 * car is in reverse (-DAA_CAMERA).
 *
 * How the stock software shows its own rear view camera was read off it
 * on the emulator (V575 0350, 2026-11-25; docs/android-auto.md, "The
 * camera"): an RGB converter on an I2C bus (address 0x4c, the settings
 * of an AD9883's registers 1, 2, 3 and 0x11) feeds the chip's video
 * input at 0xffc51000, which fills three buffers of 832 x 496 pixels in
 * turn, and the display unit's first plane shows them.  camera() does
 * the same with buffers of its own and shows that plane alone.
 *
 * NOT YET SEEN ON A UNIT.  The emulator has neither the converter nor
 * the input, so only the order of the writes is tested.  Every wait has
 * an end, and when no pictures come for a second and a half the viewer's
 * own picture is put back; the log says how each step went. */
#ifndef AAVIEWER_CAMERA_H
#define AAVIEWER_CAMERA_H
#ifdef AA_CAMERA
#include "rnse.h"
/* Called over and over: wanted, 1 while the car is in reverse. */
void camera(int wanted);
int camera_showing(void);
/* 1 after a start that brought no pictures, until reverse is left. */
extern int camera_failed;
#endif
#endif

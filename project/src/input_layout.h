#pragma once
// Pad button constants and the PS2 layout translation (game-free, unit-tested).
//
// The game reads an Xbox 360 pad (XInput). A DualShock / DualSense reaches the port through SDL as
// the same positions: Cross = A, Circle = B, Square = X, Triangle = Y, L1 = LB, R1 = RB,
// L2 = LT, R2 = RT, L3/R3 = stick clicks, Select = Back.
//
// PS2 version of Battlefield 2: Modern Combat (physical button -> what the 360 engine expects):
//   R1 fire                 -> RT (full pull)
//   R2 (hold) + right stick -> RB (weapon select)
//   R3 zoom                 -> R3 (the engine's own zoom toggle)
//   L1 jump                 -> LB (also stands up from crouch / prone)
//   L2 crouch / prone       -> LT (the engine's own lower-stance trigger; twice = dive to prone)
//   Square hotswap          -> X
//   Circle reload           -> B
//   Triangle (parachute)    -> Y
//   Cross enter / exit      -> A
// Everything else (D-pad, Start, Select, L3 and the sticks) passes through unchanged. The face
// buttons, L1, L2 and R3 already sit where the 360 game expects them; only the shoulder / trigger
// pairs on the right side swap (R1 <-> RT, R2 <-> RB).
#include <cstdint>

namespace bf2n::input {

enum : uint16_t {
  kDpadUp = 0x0001, kDpadDown = 0x0002, kDpadLeft = 0x0004, kDpadRight = 0x0008,
  kStart = 0x0010, kBack = 0x0020, kL3 = 0x0040, kR3 = 0x0080,
  kLB = 0x0100, kRB = 0x0200, kA = 0x1000, kB = 0x2000, kX = 0x4000, kY = 0x8000,
};
constexpr uint8_t kTriggerDown = 64;

struct PadIn {
  uint16_t buttons = 0;
  uint8_t lt = 0, rt = 0;
};

// Physical PS2-layout pad -> the pad state the game's original layout expects.
inline PadIn Ps2ToGame(PadIn in, bool sprint_key = false) {
  PadIn out;
  out.buttons = in.buttons & (kDpadUp | kDpadDown | kDpadLeft | kDpadRight | kStart | kBack | kL3 |
                              kR3 | kLB | kA | kB | kX | kY);
  if (sprint_key) out.buttons |= kL3;
  if (in.rt >= kTriggerDown) out.buttons |= kRB;  // R2 held: weapon select
  out.lt = in.lt;                                  // L2: crouch / prone
  out.rt = (in.buttons & kRB) ? 255 : 0;           // R1: fire
  return out;
}

}  // namespace bf2n::input

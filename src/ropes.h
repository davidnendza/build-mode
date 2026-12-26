// Which rope nodes (logic type 8) go together: the workbench's own rules (fit test 0x581920, one-or-many 0x581ae0). The game's loader checks none of this. Pure C++.
#pragma once

namespace ropes {
// A node's kind as nodes_table.h has it: the definition's logic_gate_subtype, plus 16 * its weapon_class for ammo belts
// (a size only joins itself). -1: not known.
enum { kRope = 0, kHose = 1, kCable = 2, kWinch = 3, kPulley = 5, kNet = 7, kHosePulley = 8, kCablePulley = 9, kSail = 10, kBelt = 11, kDuct = 12 };
inline bool fits(int a, int b) {
    if (a < 0 || b < 0) return false;
    if (a == b) return true;
    if (a > b) { const int t = a; a = b, b = t; }
    if (a == kWinch || b == kWinch) return a != kNet && b != kNet && b < kSail;
    return (a == kRope && b == kPulley) || (a == kHose && b == kHosePulley) || (a == kCable && b == kCablePulley);
}
inline bool many(int a, int b) { // else each of the two nodes holds this one alone
    const auto free = [](int k) { return k == kRope || k == kNet || k == kSail; };
    return free(a) && free(b);
}
inline const char* name(int k) {
    switch (k < 0 ? -1 : k & 15) {
    case kRope: case kPulley: return "rope";
    case kHose: case kHosePulley: return "fluid hose";
    case kCable: case kCablePulley: return "electric cable";
    case kWinch: return "winch";
    case kNet: return "net";
    case kSail: return "sail";
    case kBelt: return "ammo belt";
    case kDuct: return "duct";
    }
    return "rope";
}
} // namespace ropes

// Every part by number: the built-in ones (parts_table.h, 0 up to kPartCount - 1), then the parts from mods (mod_pool.h
// fills those in while the game runs). An entry never changes or goes once it is there, so any thread may read the ones
// below count(). The numbers are this program's own: another computer numbers its mod parts its own way.
#pragma once
#include <atomic>
#include "parts_table.h"
namespace parts {
constexpr int kMostMods = 1024, kAll = kPartCount + kMostMods;
inline PartDef g_mod_def[kMostMods] = {};
inline std::atomic<int> g_mod_count{0};
inline int count() { return kPartCount + g_mod_count.load(std::memory_order_acquire); }
inline bool built_in(const PartDef* d) { return d >= kParts && d < kParts + kPartCount; }
inline bool from_mod(const PartDef* d) { return d >= g_mod_def && d < g_mod_def + kMostMods; }
inline int index_of(const PartDef* d) { return built_in(d) ? int(d - kParts) : from_mod(d) ? kPartCount + int(d - g_mod_def) : -1; }
inline bool valid(int i) { return i >= 0 && i < count(); }
inline const PartDef& at(int i) { return i < kPartCount ? kParts[i] : g_mod_def[i - kPartCount]; } // (i: valid)
// A cell of a mod part that is only room it takes up, maybe far from the rest of it (some monitors): not where it is.
// (The built-in parts keep the rule they were made with.)
inline bool ghost_cell(const PartDef* d, int k) { return from_mod(d) && !d->aim[k]; }
} // namespace parts

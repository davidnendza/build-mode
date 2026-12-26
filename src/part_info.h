// What is known about a part, built-in or from a mod (parts_all.h): shared by the mod and its tests.
#pragma once
#include "mod_pool.h"
#include "nodes_table.h"
inline bool in_table(const parts::PartDef* d) { return parts::built_in(d); }     // one of the game's own
inline bool known(const parts::PartDef* d) { return parts::index_of(d) >= 0; }  // ... or one from a mod whose shape is known (mod_pool.h)
// What a node of a part is, in its own cells: f(x, y, z, type, output?, label, rope kind).
template <class F>
void def_nodes(const parts::PartDef* d, F f) {
    if (in_table(d)) {
        const size_t i = size_t(d - parts::kParts);
        for (size_t k = nodes::kFirst[i]; k < nodes::kFirst[i + 1]; ++k) {
            const nodes::NodeDef& n = nodes::kNodes[k];
            f(n.x, n.y, n.z, int(n.type), n.out != 0, n.label, int(n.rope));
        }
    } else if (const modpool::Part* p = modpool::part(d)) {
        for (const modpool::Node& n : p->s.nodes) f(n.x, n.y, n.z, int(n.type), n.out != 0, n.label.c_str(), 0);
    }
}

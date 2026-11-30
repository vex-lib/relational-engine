#ifndef RE_TEST_EDGE_EXHAUST_H
#define RE_TEST_EDGE_EXHAUST_H

#include "vex.h"

/**
 * Executes the 4-tier (2 + e)^k combinatorial exhaustion, poison-value,
 * seeded chaos, and CVE memory-fault suite for vex/re.
 * @param seed deterministic PRNG seed for Tier 3 chaos sampling
 * @return true when all 4 tiers pass
 */
bool ReEdgeExhaust_runAll(u64 seed);

#endif

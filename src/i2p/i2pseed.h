#ifndef TRIANGLES_I2PSEED_H
#define TRIANGLES_I2PSEED_H

// Hardcoded I2P seed nodes for initial peer discovery.
// These are .b32.i2p addresses (Destination hashes).
// Nodes must run i2pd (embedded or external) with a server tunnel
// forwarding to the Triangles P2P port.
//
// FULL-FLEET MESH (2026-12-07): the previous list was a 2026-08-05 capture of
// destinations that no longer exist — every entry has since been re-keyed, so
// none of them could ever connect. These are the CURRENT fleet destinations,
// live-verified 2026-12-07 against each host's i2pd webconsole server-tunnel
// state. Column 1 carries the per-seed port for the same reason as
// onionseed.h: the fleet is not uniform (24113 vs the pi's 24112).
//
// Keep in lockstep with node_embedded::DEFAULT_PEER_SEEDS in tri7.
//
// Dynamic seeds are also available at:
//   https://seeds.cryptographic-triangles.org/i2p-seeds.txt
static const char *strMainNetI2PSeed[][2] = {
    // SAMI-PC - authoritative wallet node (main PC)
    {"mb3ox52uzwh7d7u6ct6mdapcsyqcxiffz53hlydwsr7cwhvys5za.b32.i2p", "24113"},
    // DNS2 - primary bootstrap server (194.233.88.206)
    {"ztj5lcg4tgcn7lh7wlrgvmfhf42itoetwgh42doogu7w3gdhxtbq.b32.i2p", "24113"},
    // DNS3 - canonical chain reference (74.208.167.19)
    {"vwvfrbucnndmvo6lwmpeefpucvqzmwnj5xy2gviebbmyu5qjtdia.b32.i2p", "24113"},
    // Hetzner Helsinki - ARM64 staking node (46.62.249.20); listens 24112
    {"yomtrxhe7whbmvc2sjp75hs4lijc75hxxssakdeuzzzdmifkd5dq.b32.i2p", "24112"},
    {nullptr, nullptr}
};

static const char *strTestNetI2PSeed[][2] = {
    {nullptr, nullptr}
};

#endif

#ifndef TRIANGLES_ONIONSEED_H
#define TRIANGLES_ONIONSEED_H

// Hardcoded onion seed nodes for initial peer discovery.
// Also fetched dynamically via https://seeds.cryptographic-triangles.org/seeds.txt
//
// FULL-FLEET MESH (2026-12-07): every fleet node that runs a live Tor endpoint
// is a seed, so any node can reach any other node from a cold start instead of
// depending on the DNS2 pair. Each entry now carries its OWN port as column 1:
// the fleet is not uniform (dns2/dns3/sami-pc listen 24113, the pi listens
// 24112), and the previous single GetDefaultPort() for all seeds pointed every
// OneShot at 24112 — i.e. the 24113 nodes were dialled on a closed port.
//
// Every address below was live-verified 2026-12-07 against the host's own
// /var/lib/tor/*/hostname + torrc, and each one passes the v3 checksum
// validation ThreadOnionSeed runs at startup (a single bad entry is fatal).
// Keep in lockstep with node_embedded::DEFAULT_PEER_SEEDS in tri7.
static const char *strMainNetOnionSeed[][2] = {
    // SAMI-PC - authoritative wallet node (main PC)
    {"tuu7h65jykj327um6jfcecqmgyq6mjn3psiay5mtald2olsswk4jcrad.onion", "24113"},
    // DNS2 - primary bootstrap server (194.233.88.206)
    {"gxvrhv3qitnc6kobrhsrse46bmcfitnybapor3or3oczzuxn6hfzxyid.onion", "24113"},
    // DNS3 - canonical chain reference (74.208.167.19)
    {"brudzmft5zvvrvlzfeywy2n7gh4bu7egsbjab4ois6xwxgnqjitxywid.onion", "24113"},
    // Hetzner Helsinki - ARM64 staking node (46.62.249.20); listens 24112
    {"ra32xf5ogzq2ialyjyptodb6ibhs4owcfvvzkvind2mz4ntrbijqk2yd.onion", "24112"},
    {nullptr, nullptr}
};

static const char *strTestNetOnionSeed[][2] = {
    {nullptr, nullptr}
};

#endif

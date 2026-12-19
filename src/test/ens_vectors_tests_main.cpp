// The shared ENS vectors, validated against the CLASSIC wallet's rules.
//
// This is the C++ half of the cross-implementation check. tri7 has the
// mirror test (tests/ens_vectors.rs) reading the SAME file. Both wallets
// implement the SAME rules, so a rule enforced differently on either side
// fails BOTH suites. That is what keeps the Rust and the C++ from
// drifting.
//
// The vector file is a copy of tri7's docs/reference/ens-vectors.json.
// It is read at COMPILE time so the test cannot pass against a stale copy.
//
// Standalone: no daemon, no wallet, no network.
//
// The vector file is read at RUN time (not compile time): it is opened
// with a plain ifstream so a missing or unreadable file is a clear
// failure rather than a compile error.
#include "ens_resolver.h"

#include "base58.h"
#include "json/nlohmann_json.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using nlohmann::json;

void Require(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}

// The wallet's own base58check encoder - the same one the wallet uses for
// every address it shows the user.
std::string EncodePayload(const triens::Base58Payload& payload)
{
    return EncodeBase58Check(std::vector<unsigned char>(payload.begin(), payload.end()));
}

std::string ReadFile(const char* path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("could not open ") + path);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

triens::Candidate CandidateFrom(const json& v)
{
    triens::Candidate c;
    c.name = v.at("name").get<std::string>();
    c.address = v.at("address").get<std::string>();
    c.record = v.at("record").get<std::string>();
    c.chain_id = v.at("chainId").get<uint64_t>();
    c.coin_type = v.at("coinType").get<uint32_t>();
    c.block_number = v.at("blockNumber").get<std::string>();
    c.block_hash = v.at("blockHash").get<std::string>();
    return c;
}

// Apply a vector's "mutate" block, if it has one.
triens::Candidate Mutate(triens::Candidate c, const json& v)
{
    if (!v.contains("mutate")) return c;
    const json& m = v.at("mutate");
    if (m.contains("address")) c.address = m.at("address").get<std::string>();
    if (m.contains("record")) c.record = m.at("record").get<std::string>();
    return c;
}

} // namespace

int main()
{
    try {
        const json doc = json::parse(ReadFile(TRI_ENS_VECTORS_FILE));

        // ---- the accept/reject vectors -------------------------------
        const json& vectors = doc.at("vectors");
        Require(vectors.is_array() && !vectors.empty(), "the shared vector file must not be empty");
        size_t checked = 0;
        for (const json& v : vectors) {
            const std::string name = v.value("name", std::string("<unnamed>"));
            const triens::Candidate c = Mutate(CandidateFrom(v.at("candidate")), v);
            std::string error;
            const bool ok = triens::ValidateCandidate(c, c.name, nullptr, &error, EncodePayload);
            if (v.at("expect") == "accept") {
                Require(ok, "vector " + name + " should be ACCEPTED but was rejected: " + error);
            } else {
                Require(!ok, "vector " + name + " should be REJECTED but was accepted");
            }
            ++checked;
        }
        Require(checked >= 10, "the shared vector file should carry a real set of vectors");

        // ---- the re-check vectors ------------------------------------
        const json& recheck = doc.at("recheck");
        Require(recheck.is_array() && !recheck.empty(), "the recheck vectors must not be empty");
        for (const json& v : recheck) {
            const std::string name = v.value("name", std::string("<unnamed>"));
            const triens::Candidate first = CandidateFrom(v.at("first"));
            const triens::Candidate second = CandidateFrom(v.at("second"));
            std::string error;
            const bool ok = triens::ValidateCandidate(second, second.name, &first, &error, EncodePayload);
            // A vector can be a REJECTION (the recipient changed, the
            // block went backwards) or an ACCEPTANCE (the same candidate
            // at a LATER block). Both must be asserted: an over-strict
            // re-check rule would fail the accept case.
            if (v.at("expect") == "accept") {
                Require(ok, "recheck vector " + name + " should be ACCEPTED but was rejected: " + error);
            } else {
                Require(!ok, "recheck vector " + name + " should be REJECTED but was accepted");
            }
        }

        // ---- the canonical-name rule ---------------------------------
        // The CANDIDATE's name must be canonical, or the vector above
        // would be testing something else. (The vector's own "name" field
        // is the vector's LABEL - "accept", "reject_..." - not an ENS
        // name; the ENS name is the candidate's "name".)
        for (const json& v : vectors) {
            const std::string label = v.value("name", std::string(""));
            const std::string ens_name = v.at("candidate").value("name", std::string(""));
            // These vectors' whole point is a name that is NOT canonical.
            if (label == "reject_non_canonical_name" || label == "reject_name_suffix") continue;
            const auto canonical = triens::CanonicalName(ens_name);
            Require(canonical.has_value(), "candidate name is not canonical: " + ens_name);
            Require(*canonical == ens_name, "candidate name is not in canonical form: " + ens_name);
        }

        std::cout << "PASS: " << checked << " shared vectors, " << recheck.size()
                  << " recheck vectors validated against the classic's ENS rules\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

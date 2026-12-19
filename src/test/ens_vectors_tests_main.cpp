// Shared ENS validation vectors loaded from docs/reference/ens-vectors.json.
#include "ens_resolver.h"
#include "ens_reverse.h"
#include "nlohmann_json.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using nlohmann::json;
using triens::Candidate;

Candidate ParseCandidate(const json& j)
{
    Candidate c;
    c.name = j.at("name").get<std::string>();
    c.address = j.at("address").get<std::string>();
    c.record = j.at("record").get<std::string>();
    c.chainId = j.at("chainId").get<uint64_t>();
    c.coinType = j.at("coinType").get<uint32_t>();
    c.blockNumber = j.at("blockNumber").get<std::string>();
    c.blockHash = j.at("blockHash").get<std::string>();
    return c;
}

bool Check(const Candidate& c, const std::string& name, const Candidate* prev = nullptr)
{
    std::string error;
    return triens::ValidateCandidate(c, name, prev, &error);
}

} // namespace

int main()
{
    try {
        std::ifstream in(ENS_VECTORS_PATH);
        if (!in) throw std::runtime_error("cannot open shared ENS vectors");
        json doc;
        in >> doc;
        int count = 0;
        for (const auto& v : doc.at("vectors")) {
            Candidate c = ParseCandidate(v.at("candidate"));
            std::string name = c.name;
            if (v.contains("mutate")) {
                for (auto it = v.at("mutate").begin(); it != v.at("mutate").end(); ++it) {
                    if (it.key() == "address") c.address = it.value().get<std::string>();
                    else if (it.key() == "record") c.record = it.value().get<std::string>();
                    else if (it.key() == "name") { c.name = it.value().get<std::string>(); name = c.name; }
                    else if (it.key() == "coinType") c.coinType = it.value().get<uint32_t>();
                    else if (it.key() == "chainId") c.chainId = it.value().get<uint64_t>();
                    else if (it.key() == "blockNumber") c.blockNumber = it.value().get<std::string>();
                    else if (it.key() == "blockHash") c.blockHash = it.value().get<std::string>();
                }
            }
            const bool expected = v.at("expect").get<std::string>() == "accept";
            if (Check(c, name) != expected)
                throw std::runtime_error("vector failed: " + v.at("name").get<std::string>());
            ++count;
        }
        for (const auto& v : doc.at("recheck")) {
            const Candidate first = ParseCandidate(v.at("first"));
            const Candidate second = ParseCandidate(v.at("second"));
            const bool expected = v.at("expect").get<std::string>() == "accept";
            if (Check(second, second.name, &first) != expected)
                throw std::runtime_error("recheck vector failed: " + v.at("name").get<std::string>());
            ++count;
        }
        for (const auto& v : doc.at("reverse")) {
            const std::string address = v.at("address").get<std::string>();
            const bool held = v.at("held").get<bool>();
            const std::string stored = v.contains("storedName") ? v.at("storedName").get<std::string>() : "";
            const std::string forward = v.contains("forwardResolvesTo") ? v.at("forwardResolvesTo").get<std::string>() : "";
            const bool expected = v.at("expect").get<std::string>() == "accept";
            Candidate c = ParseCandidate(doc.at("vectors").at(0).at("candidate"));
            c.address = forward;
            bool called = false;
            auto resolve = [&](const std::string&) -> std::optional<Candidate> {
                called = true;
                return c;
            };
            const bool ok = triens::ReverseLookup(held, stored, address, resolve).has_value();
            if (ok != expected)
                throw std::runtime_error("reverse vector failed: " + v.at("name").get<std::string>());
            if (!held && called)
                throw std::runtime_error("resolver called for unheld address");
            ++count;
        }
        {
            Candidate c = ParseCandidate(doc.at("vectors").at(0).at("candidate"));
            bool called = false;
            auto resolve = [&](const std::string&) -> std::optional<Candidate> { called = true; return c; };
            if (triens::ReverseLookup(false, "example.eth", c.address, resolve).has_value() || called)
                throw std::runtime_error("held gate failed");
            if (triens::ReverseLookup(true, "example.eth", "not-an-address", resolve).has_value())
                throw std::runtime_error("malformed reverse address accepted");
            ++count;
        }
        {
            Candidate c = ParseCandidate(doc.at("vectors").at(0).at("candidate"));
            if (Check(c, "EXAMPLE.ETH")) throw std::runtime_error("uppercase requested name accepted");
            c.blockNumber = "115792089237316195423570985008687907853269984665640564039457584007913129639935";
            if (!Check(c, c.name)) throw std::runtime_error("max block rejected");
            c.blockNumber = "115792089237316195423570985008687907853269984665640564039457584007913129639936";
            if (Check(c, c.name)) throw std::runtime_error("over-max block accepted");
            ++count;
        }
        std::cout << "PASS: " << count << " shared ENS vectors loaded from docs/reference/ens-vectors.json\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

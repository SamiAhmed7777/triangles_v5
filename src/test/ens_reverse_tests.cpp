// The wallet-local ENS reverse-record rules: the held-address rule and
// the forward-check.
//
// The rule the owner asked for: a name can only be looked up for an
// address the wallet HOLDS, and the refusal happens LOCALLY, before any
// resolver query, so nothing about addresses the wallet does not hold
// leaves the machine.
//
// These tests use a REAL wallet, so the held set comes from the wallet's
// own keys and keypool - not a mock.
#include "ens_reverse.h"

#include <boost/test/unit_test.hpp>

#include "base58.h"
#include "key.h"
#include "wallet.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

namespace {

// A forward-resolve that ALWAYS fails. The held-address refusal must
// happen before this is ever called.
std::string AlwaysFails(const std::string&)
{
    return std::string();
}

// A forward-resolve that answers with a fixed address.
auto ResolvesTo(const std::string& address)
{
    return [address](const std::string&) -> std::string { return address; };
}

// A FILE-BACKED wallet in a temp directory.
//
// The store is the wallet's address book, and SetAddressBookName writes
// it through to the wallet file - a non-file-backed wallet cannot
// store anything. The file is removed when the wallet goes away.
class TempWallet {
public:
    TempWallet()
    {
        path_ = std::filesystem::temp_directory_path() /
                ("tri-ens-reverse-" + std::to_string(::getpid()) + ".dat");
        std::filesystem::remove(path_);
        wallet_ = std::make_unique<CWallet>(path_.string());
    }
    ~TempWallet()
    {
        wallet_.reset();
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }
    CWallet& operator*() { return *wallet_; }
    CWallet* operator->() { return wallet_.get(); }

private:
    std::filesystem::path path_;
    std::unique_ptr<CWallet> wallet_;
};

// Addresses the wallet holds.
//
// A key taken from the keypool is a real wallet address: its key row
// exists and the wallet owns it. That is exactly the "held" case the
// reverse rules care about.
std::vector<CTrianglesAddress> HeldAddresses(CWallet& wallet)
{
    std::vector<CTrianglesAddress> out;
    wallet.TopUpKeyPool(4);
    for (int i = 0; i < 2; ++i) {
        CPubKey key;
        if (!wallet.GetKeyFromPool(key, /*fAllowReuse=*/false)) break;
        CTrianglesAddress addr;
        if (addr.Set(key.GetID())) out.push_back(addr);
    }
    return out;
}

} // namespace

BOOST_AUTO_TEST_SUITE(ens_reverse_tests)

BOOST_AUTO_TEST_CASE(wallet_holds_its_own_keypool_addresses)
{
    TempWallet temp;
    CWallet& wallet = *temp;
    const std::vector<CTrianglesAddress> held = HeldAddresses(wallet);
    BOOST_CHECK(!held.empty());
    for (const auto& addr : held) {
        // A keypool address has a real key row and has not been handed
        // out, so it is a real wallet address.
        BOOST_CHECK(triens::WalletHoldsAddress(wallet, addr.ToString()));
    }
}

BOOST_AUTO_TEST_CASE(an_address_the_wallet_does_not_hold_is_refused)
{
    TempWallet temp;
    CWallet& wallet = *temp;

    // A valid TRI address that this wallet does not hold.
    const std::string not_held = "TWrw4PfBWQkanfBfEVrAhLkhjyJaMQLNE6";
    BOOST_CHECK(!triens::WalletHoldsAddress(wallet, not_held));

    // The lookup is refused, and the refusal must NOT come from the
    // resolver: AlwaysFails would produce a different message.
    triens::ReverseMatch match;
    std::string error;
    BOOST_CHECK(!triens::LookupName(wallet, not_held, AlwaysFails, &match, &error));
    BOOST_CHECK(error.find("not held by this wallet") != std::string::npos);
    // The refusal is LOCAL: it happened before any resolver call, so the
    // error names the wallet, not the resolver.
    BOOST_CHECK(error.find("bridge") == std::string::npos);
    BOOST_CHECK(error.find("resolver") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(a_stored_name_is_only_returned_after_the_forward_check)
{
    TempWallet temp;
    CWallet& wallet = *temp;
    const std::vector<CTrianglesAddress> held = HeldAddresses(wallet);
    BOOST_REQUIRE(!held.empty());
    const std::string address = held[0].ToString();

    // Store the name against the held address. The forward resolve
    // answers with that same address, so the check passes.
    std::string error;
    BOOST_CHECK(triens::SetName(wallet, address, "example.eth",
                                ResolvesTo(address), &error));
    BOOST_CHECK(error.empty());
    BOOST_REQUIRE(triens::StoredName(wallet, address).has_value());
    BOOST_CHECK(*triens::StoredName(wallet, address) == "example.eth");

    // The lookup returns the name.
    triens::ReverseMatch match;
    BOOST_CHECK(triens::LookupName(wallet, address, ResolvesTo(address), &match, &error));
    BOOST_CHECK(match.name == "example.eth");
    BOOST_CHECK(match.address == address);

    // But when the name resolves ELSEWHERE, the stored name is NOT
    // returned - that is the spoofing defence.
    BOOST_CHECK(!triens::LookupName(wallet, address,
                                    ResolvesTo("TWrw4PfBWQkanfBfEVrAhLkhjyJaMQLNE6"),
                                    &match, &error));
    BOOST_CHECK(error.find("no longer resolves") != std::string::npos);

    // And when the forward check cannot be completed at all, the name is
    // not returned either.
    BOOST_CHECK(!triens::LookupName(wallet, address, AlwaysFails, &match, &error));
}

BOOST_AUTO_TEST_CASE(a_plain_label_is_not_a_reverse_record)
{
    TempWallet temp;
    CWallet& wallet = *temp;
    const std::vector<CTrianglesAddress> held = HeldAddresses(wallet);
    BOOST_REQUIRE(!held.empty());
    const std::string address = held[0].ToString();

    // A plain label is not an ENS name, so it is REFUSED as a name -
    // the wallet only stores ENS names as reverse records.
    std::string error;
    BOOST_CHECK(!triens::SetName(wallet, address, "my-notes", ResolvesTo(address), &error));
    BOOST_CHECK(error.find("Not a valid ENS name") != std::string::npos);
    BOOST_CHECK(!triens::StoredName(wallet, address).has_value());
    // And it does not appear in the list.
    BOOST_CHECK(triens::ListNames(wallet).empty());
}

BOOST_AUTO_TEST_CASE(one_name_one_address)
{
    TempWallet temp;
    CWallet& wallet = *temp;
    const std::vector<CTrianglesAddress> held = HeldAddresses(wallet);
    BOOST_REQUIRE(held.size() >= 2);
    const std::string first = held[0].ToString();
    const std::string second = held[1].ToString();

    std::string error;
    BOOST_CHECK(triens::SetName(wallet, first, "example.eth", ResolvesTo(first), &error));

    // The SAME name against a second held address is refused: the store
    // is keyed by address, so nothing upstream would catch the
    // ambiguity.
    BOOST_CHECK(!triens::SetName(wallet, second, "example.eth", ResolvesTo(second), &error));
    BOOST_CHECK(error.find("already stored") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(a_name_is_not_stored_when_it_does_not_resolve_to_the_address)
{
    TempWallet temp;
    CWallet& wallet = *temp;
    const std::vector<CTrianglesAddress> held = HeldAddresses(wallet);
    BOOST_REQUIRE(!held.empty());
    const std::string address = held[0].ToString();

    std::string error;
    // The name resolves ELSEWHERE, so it is refused and NOT stored.
    BOOST_CHECK(!triens::SetName(wallet, address, "example.eth",
                                 ResolvesTo("TWrw4PfBWQkanfBfEVrAhLkhjyJaMQLNE6"), &error));
    BOOST_CHECK(error.find("does not resolve") != std::string::npos);
    BOOST_CHECK(!triens::StoredName(wallet, address).has_value());
}

BOOST_AUTO_TEST_SUITE_END()

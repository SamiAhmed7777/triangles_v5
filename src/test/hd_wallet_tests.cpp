// HD wallet (BIP39 + BIP32) tests. Added 2026-07-04 during the test audit —
// this security-critical derivation path previously had ZERO coverage.
//
// Vectors are the canonical ones:
//   - BIP39: Trezor english test vector (all-zero 128-bit entropy).
//   - BIP32: test vector 1 from the BIP32 spec.
#include <boost/test/unit_test.hpp>

#include "../hdwallet.h"

#include <string>
#include <vector>
#include <cstdio>

namespace {

std::string ToHex(const unsigned char* p, size_t n)
{
    static const char* h = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; i++) { s += h[p[i] >> 4]; s += h[p[i] & 0xf]; }
    return s;
}

} // namespace

BOOST_AUTO_TEST_SUITE(hd_wallet_tests)

// BIP39 Trezor vector: all-zero 128-bit entropy -> known 12-word phrase, and
// with passphrase "TREZOR" -> known 64-byte seed.
BOOST_AUTO_TEST_CASE(bip39_trezor_vector)
{
    const std::string mnemonic =
        "abandon abandon abandon abandon abandon abandon "
        "abandon abandon abandon abandon abandon about";

    BOOST_CHECK(hd::CheckMnemonic(mnemonic));

    unsigned char seed[64];
    BOOST_CHECK(hd::MnemonicToSeed(mnemonic, "TREZOR", seed));
    BOOST_CHECK_EQUAL(
        ToHex(seed, 64),
        "c55257c360c07c72029aebc1b53c05ed0362ada38ead3e3e9efa3708e5349553"
        "1f09a6987599d18264c1e1c92f2cf141630c7a3c4ab7c81b2f001698e7463b04");
}

// A phrase with a corrupted checksum word must be rejected.
BOOST_AUTO_TEST_CASE(bip39_bad_checksum_rejected)
{
    // Same as the Trezor phrase but last word swapped to another valid word,
    // which breaks the checksum.
    const std::string bad =
        "abandon abandon abandon abandon abandon abandon "
        "abandon abandon abandon abandon abandon abandon";
    BOOST_CHECK(!hd::CheckMnemonic(bad));

    // Non-wordlist token must also be rejected.
    BOOST_CHECK(!hd::CheckMnemonic("zzzz not real bip39 words here at all foo bar baz qux"));
    // Wrong word count.
    BOOST_CHECK(!hd::CheckMnemonic("abandon abandon abandon"));
}

// BIP32 test vector 1: seed 000102...0f -> known master key + chain code,
// and m/0H -> known child key + chain code.
BOOST_AUTO_TEST_CASE(bip32_vector1_master_and_hardened_child)
{
    unsigned char seed[16];
    for (int i = 0; i < 16; i++) seed[i] = (unsigned char)i;

    hd::ExtKey master;
    BOOST_CHECK(hd::MasterFromSeed(seed, sizeof(seed), master));
    BOOST_CHECK_EQUAL(ToHex(master.key, 32),
        "e8f32e723decf4051aefac8e2c93c9c5b214313817cdb01a1494b917c8436b35");
    BOOST_CHECK_EQUAL(ToHex(master.chaincode, 32),
        "873dff81c02f525623fd1fe5167eac3a55a049de3d314bb42ee227ffed37d508");

    hd::ExtKey child;
    BOOST_CHECK(hd::CKDpriv(master, 0u | hd::HARDENED, child));
    BOOST_CHECK_EQUAL(ToHex(child.key, 32),
        "edb2e14f9ee77d26dd93b4ecede8d16ed408ce149b6cd80b0715a2d911a0afea");
    BOOST_CHECK_EQUAL(ToHex(child.chaincode, 32),
        "47fdacbd0f1097043b78c63c20c34ef4ed9a111d980047ad16282c7ae6236141");
}

// DeriveTriangles must be deterministic and index-sensitive.
BOOST_AUTO_TEST_CASE(derive_triangles_deterministic)
{
    const std::string mnemonic =
        "abandon abandon abandon abandon abandon abandon "
        "abandon abandon abandon abandon abandon about";

    unsigned char a[32], b[32], c[32];
    BOOST_CHECK(hd::DeriveTriangles(mnemonic, "", 0, 0, 0, a));
    BOOST_CHECK(hd::DeriveTriangles(mnemonic, "", 0, 0, 0, b));
    BOOST_CHECK(hd::DeriveTriangles(mnemonic, "", 0, 0, 1, c));

    // Same path -> identical key.
    BOOST_CHECK_EQUAL(ToHex(a, 32), ToHex(b, 32));
    // Different index -> different key.
    BOOST_CHECK(ToHex(a, 32) != ToHex(c, 32));
}

// The SLIP-44 registration changed the new-wallet coin type from 2222 to 2223.
// These tests pin the three facts that make that safe.
BOOST_AUTO_TEST_CASE(coin_type_is_registered_2223_and_legacy_2222)
{
    BOOST_CHECK_EQUAL(hd::TRI_COIN_TYPE, 2223u);
    BOOST_CHECK_EQUAL(hd::TRI_COIN_TYPE_LEGACY, 2222u);
    BOOST_CHECK(hd::TRI_COIN_TYPE != hd::TRI_COIN_TYPE_LEGACY);
}

// A wallet created before the registration must derive byte-identical keys
// afterwards, or its owner loses access on restore. This pins the legacy path.
BOOST_AUTO_TEST_CASE(legacy_derivation_is_unchanged_by_the_registration)
{
    const std::string mnemonic =
        "abandon abandon abandon abandon abandon abandon "
        "abandon abandon abandon abandon abandon about";

    unsigned char by_const[32], by_name[32], new_path[32];
    BOOST_CHECK(hd::DeriveTrianglesWithCoinType(mnemonic, "", 0, 0, 0, 2222u, by_const));
    BOOST_CHECK(hd::DeriveTrianglesLegacy2222(mnemonic, "", 0, 0, 0, by_name));
    BOOST_CHECK(hd::DeriveTriangles(mnemonic, "", 0, 0, 0, new_path));

    // The two ways of asking for the legacy path must agree exactly.
    BOOST_CHECK_EQUAL(ToHex(by_const, 32), ToHex(by_name, 32));
    // And the new path must be a genuinely different key, or the fallback
    // would be pointless.
    BOOST_CHECK(ToHex(by_name, 32) != ToHex(new_path, 32));
}

// DeriveTriangles must be exactly the generic call at the registered coin type,
// not a parallel code path that could drift from it.
BOOST_AUTO_TEST_CASE(derive_triangles_equals_generic_at_registered_type)
{
    const std::string mnemonic =
        "abandon abandon abandon abandon abandon abandon "
        "abandon abandon abandon abandon abandon about";

    unsigned char named[32], generic[32];
    BOOST_CHECK(hd::DeriveTriangles(mnemonic, "25th word", 0, 0, 2, named));
    BOOST_CHECK(hd::DeriveTrianglesWithCoinType(mnemonic, "25th word", 0, 0, 2,
                                                hd::TRI_COIN_TYPE, generic));
    BOOST_CHECK_EQUAL(ToHex(named, 32), ToHex(generic, 32));
}

// Cross-implementation agreement. These literals are the values tri7's Rust
// wallet derives for the same mnemonic and path (tests/coin_type_cross_check.rs
// prints them). If the two codebases ever disagree, a wallet created in one and
// restored in the other shows an empty balance while each stays internally
// consistent — so the agreement has to be pinned as data, not assumed.
BOOST_AUTO_TEST_CASE(keys_match_the_rust_implementation) {
    const std::string mnemonic =
        "abandon abandon abandon abandon abandon abandon "
        "abandon abandon abandon abandon abandon about";

    unsigned char k[32];

    // Registered path m/44'/2223'/0'/0/0
    BOOST_CHECK(hd::DeriveTriangles(mnemonic, "", 0, 0, 0, k));
    BOOST_CHECK_EQUAL(ToHex(k, 32),
        "793818ceb675caf19085530cceeeb70e79d42e1d02139dc6ea003b3f6355d869");

    // Legacy path m/44'/2222'/0'/0/0 — this is also the value the pre-change
    // oracle test has always asserted, which is the proof old wallets are safe.
    BOOST_CHECK(hd::DeriveTrianglesLegacy2222(mnemonic, "", 0, 0, 0, k));
    BOOST_CHECK_EQUAL(ToHex(k, 32),
        "0a3178756e79fefde873798a7f256b3a6c932f9123eea605dbbf5745c03a3637");
}

BOOST_AUTO_TEST_SUITE_END()

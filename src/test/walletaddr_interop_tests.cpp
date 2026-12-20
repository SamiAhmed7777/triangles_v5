// Copyright (c) 2026 The Cryptographic Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying COPYING.
//
// The classic wallet's half of the shared walletaddr interop vectors.
//
// The vectors live in src/test/walletaddr-interop-vectors.json and are
// byte-identical to tri7's docs/reference/walletaddr-interop-vectors.json.
// The tri7 wallet validates the SAME file. That is what proves the two
// implementations agree on the wire format: if either side computed a
// different signed hash, a different signature encoding or a different
// payload layout, one of the two suites would fail.
//
// This test uses the classic's REAL cryptographic code - CKey::SignCompact,
// CKey::SetCompactSignature, the real Hash() and the real address
// encoding - not a reimplementation of them. A test that reimplemented the
// format would only prove that the reimplementation matches itself.
//
// What is proven:
//   1. The classic's signed-hash layout (CDataStream << magic << onion,
//      then Hash() = double sha256) produces the SAME bytes as tri7's
//      walletaddr_signed_hash. The vector carries the signed bytes and the
//      hash, so the layout is checked byte-for-byte, not asserted.
//   2. A signature tri7 produced over those bytes VERIFIES in the classic
//      with the classic's own SetCompactSignature, and recovers to the
//      pubkey that controls the claimed TRI address.
//   3. The payload tri7 produced parses with the classic's stream reader
//      (vRecv >> triAddr >> vchSig), which is the exact parse the
//      classic's node handler performs.
//   4. The classic's OWN signature over the same bytes is byte-identical
//      to tri7's - the encodings agree, not just the verifications.
//   5. Each negative vector is REJECTED.
#include <boost/test/unit_test.hpp>

#include "base58.h"
#include "key.h"
#include "serialize.h"
#include "uint256.h"
#include "util.h"

#include <cstdio>
#include <string>
#include <vector>

#include "json/json_compat.h"

using namespace json_spirit;

namespace {

// The canonical magic, exactly as the classic's `strMessageMagic`.
//
// The real constant lives in main.cpp, which the test binary does not
// link, so it is DEFINED here rather than referenced.
//
// WHAT THIS DOES AND DOES NOT PROTECT: the vector file carries the magic
// too, and the signed_bytes_hex in it is checked byte-for-byte below -
// so if THIS constant drifted, the suite would fail. It does NOT detect a
// change to main.cpp's copy: that constant is not linked here, and no
// assertion compares the two. A change to main.cpp's magic would be
// caught by the walletaddr handling itself (the signed bytes would no
// longer match a peer's), not by this suite.
const std::string strMessageMagic = "Triangles Signed Message:\n";

std::vector<unsigned char> HexToBytes(const std::string& hex)
{
    std::vector<unsigned char> out;
    if (hex.size() % 2 != 0) return out;
    for (size_t i = 0; i < hex.size(); i += 2) {
        const auto byte = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const int hi = byte(hex[i]);
        const int lo = byte(hex[i + 1]);
        if (hi < 0 || lo < 0) return {};
        out.push_back(static_cast<unsigned char>((hi << 4) | lo));
    }
    return out;
}

std::string BytesToHex(const std::vector<unsigned char>& bytes)
{
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const unsigned char b : bytes) {
        out.push_back(hex[b >> 4]);
        out.push_back(hex[b & 0x0f]);
    }
    return out;
}

/// The exact bytes the classic signs, rebuilt the way the classic's node
/// handler builds them: a CDataStream with the magic then the onion, and
/// Hash() over the stream. The vector carries these bytes, so this must
/// reproduce them exactly - not merely "hash something".
std::vector<unsigned char> ClassicSignedBytes(const std::string& onion)
{
    CDataStream ss(SER_GETHASH, 0);
    ss << strMessageMagic;
    ss << onion;
    return std::vector<unsigned char>(ss.begin(), ss.end());
}

/// Read the shared vector file. It is opened at RUN time so a missing or
/// unreadable file is a clear failure rather than a compile error.
Value LoadVectors()
{
    // The path is relative to the repository root: the Boost suite is run
    // from there (the same reason consensus_safety_tests needs it).
    const std::string path = "src/test/walletaddr-interop-vectors.json";
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        throw std::runtime_error("walletaddr interop vectors: cannot open " + path +
                                 " (run the suite from the repository root)");
    }
    std::string text;
    char buffer[4096];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof(buffer), file)) > 0) text.append(buffer, got);
    std::fclose(file);

    Value doc;
    if (!json_spirit::read(text, doc)) {
        throw std::runtime_error("walletaddr interop vectors: cannot parse " + path);
    }
    return doc;
}

/// json_spirit's Object is a std::vector<Pair>, so it has no .find: a
/// linear scan is the only way to look a member up.
///
/// NOTE: json_spirit's Value::get_obj() returns the object BY VALUE, so
/// a pointer into its result would dangle the moment the temporary died.
/// Everything here therefore returns by VALUE, never a reference or a
/// pointer into a temporary.
bool Member(const Object& obj, const std::string& name, Value& out)
{
    for (const auto& pair : obj) {
        if (pair.name_ == name) {
            out = pair.value_;
            return true;
        }
    }
    return false;
}

Value Vectors(const Value& doc)
{
    Value vectors;
    if (!Member(doc.get_obj(), "vectors", vectors) || vectors.type() != obj_type) {
        throw std::runtime_error("walletaddr interop vectors: no 'vectors' object");
    }
    return vectors;
}

Value Vector(const Value& doc, const std::string& name)
{
    Value vector;
    if (!Member(Vectors(doc).get_obj(), name, vector)) {
        throw std::runtime_error("walletaddr interop vectors: missing vector " + name);
    }
    return vector;
}

/// A string member of an object.
std::string Str(const Value& obj, const std::string& name)
{
    Value member;
    if (!Member(obj.get_obj(), name, member) || member.type() != str_type) {
        throw std::runtime_error("walletaddr interop vectors: missing string member " + name);
    }
    return member.get_str();
}

/// Build the key from the vector's secret bytes.
CKey KeyFromSecret(const std::vector<unsigned char>& secret)
{
    CKey key;
    // SetSecret is the public entry point (CKey::Set is protected). The
    // compressed flag must be TRUE: the classic's SetCompactSignature
    // recovers a COMPRESSED pubkey, and tri7 only ever signs compressed
    // keys, so an uncompressed key would not interoperate.
    key.SetSecret(CSecret(secret.begin(), secret.end()), true);
    return key;
}

} // namespace

BOOST_AUTO_TEST_SUITE(walletaddr_interop_tests)

/// The classic's signed-hash layout must produce the SAME bytes and hash
/// that tri7 produced. This is the interoperability claim itself.
BOOST_AUTO_TEST_CASE(classic_signed_hash_layout_matches_the_shared_vector)
{
    const Value doc = LoadVectors();
    const Value v = Vector(doc, "walletaddr_signing");
    const std::string onion = Str(v, "onion");
    const std::string signed_bytes_hex = Str(v, "signed_bytes_hex");
    const std::string signed_hash_hex = Str(v, "signed_hash_hex");

    // 1. The BYTES are identical - the serialization layout agrees.
    const std::vector<unsigned char> ours = ClassicSignedBytes(onion);
    BOOST_CHECK_EQUAL(BytesToHex(ours), signed_bytes_hex);

    // 2. The HASH is identical - and Hash() is double sha256, which is
    //    what tri7's sha256d does.
    //
    //    BYTE ORDER: the classic's uint256 is a `unsigned int pn[8]`
    //    whose MEMORY holds the SHA-256 output verbatim (Hash() writes
    //    the digest straight into &hash), so begin()/end() - which
    //    reinterpret that memory as bytes - yield the RAW digest. That
    //    is exactly tri7's Hash ([u8; 32]), so the two agree bit for
    //    bit. GetHex() is a DISPLAY convention that prints the words
    //    reversed, so it is deliberately NOT used for this comparison.
    const uint256 hash = Hash(ours.begin(), ours.end());
    BOOST_CHECK_EQUAL(BytesToHex(std::vector<unsigned char>(hash.begin(), hash.end())),
                      signed_hash_hex);
}

/// A signature tri7 produced must VERIFY with the classic's own
/// SetCompactSignature, and recover to the pubkey that controls the
/// claimed TRI address.
BOOST_AUTO_TEST_CASE(a_tri7_signature_verifies_with_the_classics_own_verifier)
{
    const Value doc = LoadVectors();
    const Value v = Vector(doc, "walletaddr_signing");
    const auto& o = v.get_obj();

    const std::string onion = Str(o, "onion");
    const std::string address = Str(o, "address");
    const std::vector<unsigned char> sig = HexToBytes(Str(o, "signature_hex"));
    BOOST_REQUIRE_EQUAL(sig.size(), 65U);

    // The classic's exact verify path (onion_v3.cpp HandleWalletAddrResponse).
    const std::vector<unsigned char> onion_bytes = ClassicSignedBytes(onion);
    const uint256 hash = Hash(onion_bytes.begin(), onion_bytes.end());
    CKey key;
    BOOST_REQUIRE(key.SetCompactSignature(hash, sig));

    // The recovered pubkey must control the claimed address - the classic
    // checks this with key.GetPubKey().GetID() != claimedKeyID.
    CTrianglesAddress claimed(address);
    BOOST_REQUIRE(claimed.IsValid());
    CKeyID claimedKeyID;
    BOOST_REQUIRE(claimed.GetKeyID(claimedKeyID));
    BOOST_CHECK(key.GetPubKey().GetID() == claimedKeyID);
}

/// The classic's OWN signature over the same bytes must be byte-identical
/// to tri7's. This proves the ENCODINGS agree, not merely that each side
/// can verify the other's signature.
BOOST_AUTO_TEST_CASE(the_classics_signature_is_byte_identical_to_tri7s)
{
    const Value doc = LoadVectors();
    const Value v = Vector(doc, "walletaddr_signing");
    const auto& o = v.get_obj();

    const std::string onion = Str(o, "onion");
    const std::vector<unsigned char> secret = HexToBytes(Str(o, "secret_hex"));
    BOOST_REQUIRE_EQUAL(secret.size(), 32U);

    CKey key = KeyFromSecret(secret);
    BOOST_REQUIRE(key.IsValid());

    // The address the key controls must be the vector's address - so the
    // vector was built from this secret.
    CTrianglesAddress ours;
    BOOST_REQUIRE(ours.Set(key.GetPubKey().GetID()));
    BOOST_CHECK_EQUAL(ours.ToString(), Str(o, "address"));

    const std::vector<unsigned char> onion_bytes = ClassicSignedBytes(onion);
    const uint256 hash = Hash(onion_bytes.begin(), onion_bytes.end());
    std::vector<unsigned char> sig;
    BOOST_REQUIRE(key.SignCompact(hash, sig));
    BOOST_REQUIRE_EQUAL(sig.size(), 65U);

    // A compressed-key recovery id: 27 + recid + 4 with recid 0..3, so
    // 31..34 - which tri7 also produces.
    BOOST_CHECK(sig[0] >= 31 && sig[0] <= 34);

    // BYTE-IDENTICAL to tri7's signature.
    BOOST_CHECK_EQUAL(BytesToHex(sig), Str(o, "signature_hex"));
}

/// The payload tri7 produced must parse with the classic's stream reader -
/// the exact parse the classic's node handler performs
/// (vRecv >> triAddr >> vchSig).
BOOST_AUTO_TEST_CASE(a_tri7_payload_parses_with_the_classics_stream_reader)
{
    const Value doc = LoadVectors();
    const Value v = Vector(doc, "walletaddr_signing");
    const auto& o = v.get_obj();

    const std::vector<unsigned char> payload = HexToBytes(Str(o, "payload_hex"));
    BOOST_REQUIRE(!payload.empty());

    CDataStream ss(std::vector<unsigned char>(payload), SER_NETWORK, PROTOCOL_VERSION);
    std::string triAddr;
    std::vector<unsigned char> vchSig;
    ss >> triAddr;
    ss >> vchSig;

    BOOST_CHECK_EQUAL(triAddr, Str(o, "address"));
    BOOST_REQUIRE_EQUAL(vchSig.size(), 65U);
    BOOST_CHECK_EQUAL(BytesToHex(vchSig), Str(o, "signature_hex"));
}

/// A signature made over a DIFFERENT onion must not verify for the
/// requested one. This is the fail-closed property: a peer cannot present
/// a signature for one onion and have it accepted for another.
BOOST_AUTO_TEST_CASE(a_signature_over_a_different_onion_is_rejected)
{
    const Value doc = LoadVectors();
    const Value v = Vector(doc, "walletaddr_signing");
    const Value w = Vector(doc, "reject_wrong_onion");
    const auto& vo = v.get_obj();
    const auto& wo = w.get_obj();

    const std::string onion = Str(vo, "onion");
    const std::string other = Str(wo, "other_onion");
    const std::vector<unsigned char> sig = HexToBytes(Str(vo, "signature_hex"));

    // The hash over the OTHER onion differs from the vector's hash.
    //
    // NOTE: the signed bytes are bound to a NAMED vector. Writing
    // Hash(ClassicSignedBytes(other).begin(), ClassicSignedBytes(other).end())
    // would take the two iterators from TWO DIFFERENT temporaries, which
    // is undefined behaviour - and it silently produced a garbage digest.
    const std::vector<unsigned char> other_bytes = ClassicSignedBytes(other);
    const uint256 other_hash = Hash(other_bytes.begin(), other_bytes.end());
    BOOST_CHECK_EQUAL(BytesToHex(std::vector<unsigned char>(other_hash.begin(), other_hash.end())),
                      Str(wo, "other_signed_hash_hex"));
    BOOST_CHECK(BytesToHex(std::vector<unsigned char>(other_hash.begin(), other_hash.end())) !=
                Str(wo, "signed_hash_hex"));

    // The signature does NOT authenticate the other onion.
    //
    // IMPORTANT - how the rejection actually works: secp256k1's
    // recovery RECOVERS a public key for ANY (hash, signature) pair; it
    // does not check that the signature was made by a particular key.
    // So SetCompactSignature SUCCEEDS here and returns a DIFFERENT pubkey.
    // The rejection is the classic's NEXT check: the recovered pubkey's
    // KeyID must equal the KeyID of the claimed TRI address
    // (onion_v3.cpp HandleWalletAddrResponse). This test asserts THAT,
    // because that is the property that actually protects the wallet.
    CKey key;
    BOOST_REQUIRE(key.SetCompactSignature(other_hash, sig));

    // The recovered key must NOT control the claimed address.
    CTrianglesAddress claimed(Str(vo, "address"));
    BOOST_REQUIRE(claimed.IsValid());
    CKeyID claimedKeyID;
    BOOST_REQUIRE(claimed.GetKeyID(claimedKeyID));
    BOOST_CHECK(key.GetPubKey().GetID() != claimedKeyID);

    // And it DOES verify against the requested onion's hash - so the
    // rejection above is about the onion, not about a broken signature.
    const std::vector<unsigned char> onion_bytes = ClassicSignedBytes(onion);
    const uint256 hash = Hash(onion_bytes.begin(), onion_bytes.end());
    CKey good;
    BOOST_REQUIRE(good.SetCompactSignature(hash, sig));
    BOOST_CHECK(good.GetPubKey().GetID() == claimedKeyID);
}

/// A corrupted signature must fail verification.
BOOST_AUTO_TEST_CASE(a_corrupt_signature_is_rejected)
{
    const Value doc = LoadVectors();
    const Value v = Vector(doc, "walletaddr_signing");
    const Value w = Vector(doc, "reject_corrupt_signature");
    const auto& vo = v.get_obj();

    const std::string onion = Str(vo, "onion");
    const std::vector<unsigned char> corrupt = HexToBytes(Str(w, "signature_hex"));
    BOOST_REQUIRE_EQUAL(corrupt.size(), 65U);

    const std::vector<unsigned char> onion_bytes = ClassicSignedBytes(onion);
    const uint256 hash = Hash(onion_bytes.begin(), onion_bytes.end());
    // A corrupted signature either fails to parse/recover, or recovers a
    // pubkey that does NOT control the claimed address. Either way the
    // classic's check rejects it. (Recovery itself succeeds for most
    // byte patterns - see the note in the wrong-onion test.)
    CKey key;
    bool recovered = key.SetCompactSignature(hash, corrupt);
    if (recovered) {
        CTrianglesAddress claimed(Str(vo, "address"));
        BOOST_REQUIRE(claimed.IsValid());
        CKeyID claimedKeyID;
        BOOST_REQUIRE(claimed.GetKeyID(claimedKeyID));
        BOOST_CHECK(key.GetPubKey().GetID() != claimedKeyID);
    } else {
        BOOST_CHECK(true); // rejected at the parse/recover step
    }
}

/// A payload whose address length prefix does not match the bytes present
/// must be rejected by the stream reader - the classic must not accept a
/// truncated or mismatched reply.
BOOST_AUTO_TEST_CASE(a_payload_with_a_mismatched_length_prefix_is_rejected)
{
    const Value doc = LoadVectors();
    const Value w = Vector(doc, "reject_truncated_payload");
    const std::vector<unsigned char> payload = HexToBytes(Str(w, "payload_hex"));
    BOOST_REQUIRE(!payload.empty());

    // The prefix says one more byte than the string actually has, so the
    // reader runs past the end of the address and consumes part of the
    // signature instead. The classic's CDataStream::read sets the failbit
    // and zero-fills on a short read - so the reply is REJECTED, not
    // silently accepted with a shortened address.
    //
    // The stream is read inside a try/catch because the vector reader
    // resizes before the read fails, and a length prefix that is larger
    // than the buffer can throw std::length_error rather than set the
    // failbit. Either way the reply does not parse into a valid
    // (address, signature) pair, which is what this test asserts.
    bool threw = false;
    bool short_read = false;
    std::string triAddr;
    std::vector<unsigned char> vchSig;
    try {
        CDataStream ss(std::vector<unsigned char>(payload), SER_NETWORK, PROTOCOL_VERSION);
        ss >> triAddr;
        ss >> vchSig;
        short_read = ss.fail();
    } catch (const std::exception&) {
        threw = true;
    }

    // EITHER the read fails cleanly, OR the parse throws. What must NOT
    // happen is a successful parse into a usable reply.
    BOOST_CHECK(threw || short_read || triAddr.empty() || vchSig.size() != 65U);

    // And the address must NEVER be the vector's address: a
    // length-prefix mismatch must not yield the claimed address. This is
    // checked UNCONDITIONALLY, not only when the signature happened to
    // come out at the right length - otherwise the check would be dead
    // code for this fixture and would protect nothing.
    //
    // The address is read from the VECTOR, not hardcoded, so the test
    // survives a regenerated fixture.
    const Value signing = Vector(doc, "walletaddr_signing");
    BOOST_CHECK(triAddr != Str(signing, "address"));
}

BOOST_AUTO_TEST_SUITE_END()

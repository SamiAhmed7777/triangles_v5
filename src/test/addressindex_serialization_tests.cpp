// Copyright (c) 2026 The Triangles developers
// Distributed under the MIT software license, see COPYING.

#include <boost/test/unit_test.hpp>
#include "../main.h"
#include "../addressindex.h"

namespace {
template<typename Key>
std::string DiskBytes(const Key& key)
{
    CDataStream stream(SER_DISK, CLIENT_VERSION);
    stream << key;
    return stream.str();
}

template<typename Key>
void CheckKey(const Key& key, const std::string& expected)
{
    // Independently serialized fields, not a self-consistent round trip.
    BOOST_CHECK(DiskBytes(key) == expected);
    BOOST_CHECK_EQUAL(::GetSerializeSize(key, SER_DISK, CLIENT_VERSION),
                      expected.size());
    CDataStream stream(expected.data(), expected.data() + expected.size(),
                       SER_DISK, CLIENT_VERSION);
    Key decoded;
    stream >> decoded;
    BOOST_CHECK_EQUAL(decoded.nType, key.nType);
    BOOST_CHECK(decoded.hashBytes == key.hashBytes);
    BOOST_CHECK(stream.empty());
    BOOST_CHECK(DiskBytes(decoded) == expected);
}
}

BOOST_AUTO_TEST_SUITE(addressindex_serialization_tests)

BOOST_AUTO_TEST_CASE(disk_keys_preserve_address_type_and_all_fields)
{
    const uint160 hash("0x1234567890abcdef1234567890abcdef12345678");
    const uint256 tx("0xabcdef0123456789");
    for (int type : {ADDR_TYPE_P2PKH, ADDR_TYPE_P2SH})
    {
        CDataStream balance(SER_DISK, CLIENT_VERSION);
        balance << type << hash;
        CheckKey(CAddressBalanceKey(type, hash), balance.str());

        CDataStream utxo(SER_DISK, CLIENT_VERSION);
        utxo << type << hash << tx << int(7);
        CheckKey(CAddressUtxoKey(type, hash, tx, 7), utxo.str());

        CDataStream history(SER_DISK, CLIENT_VERSION);
        history << type << hash << int(257) << int(9) << tx;
        CheckKey(CAddressTxIdKey(type, hash, 257, 9, tx), history.str());
    }
    // The old macro parameter SER_DISK == 2 was written for BOTH types.
    // Consequently a P2SH record is byte-identical to an ambiguous old key.
    CDataStream legacyBalance(SER_DISK, CLIENT_VERSION);
    legacyBalance << int(SER_DISK) << hash;
    BOOST_CHECK(legacyBalance.str() == DiskBytes(CAddressBalanceKey(ADDR_TYPE_P2SH, hash)));
    BOOST_CHECK(legacyBalance.str() != DiskBytes(CAddressBalanceKey(ADDR_TYPE_P2PKH, hash)));
    BOOST_CHECK(DiskBytes(CAddressBalanceKey(ADDR_TYPE_P2PKH, hash)) !=
                DiskBytes(CAddressBalanceKey(ADDR_TYPE_P2SH, hash)));
    BOOST_CHECK(DiskBytes(CAddressUtxoKey(ADDR_TYPE_P2PKH, hash, tx, 7)) !=
                DiskBytes(CAddressUtxoKey(ADDR_TYPE_P2SH, hash, tx, 7)));
    BOOST_CHECK(DiskBytes(CAddressTxIdKey(ADDR_TYPE_P2PKH, hash, 257, 9, tx)) !=
                DiskBytes(CAddressTxIdKey(ADDR_TYPE_P2SH, hash, 257, 9, tx)));
}

BOOST_AUTO_TEST_SUITE_END()

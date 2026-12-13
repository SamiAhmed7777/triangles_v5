// Copyright (c) 2026 The Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// Regression test for the legacy secure-messaging receive path.
//
// A peer may declare a record payload length (SecureMessage::nPayload) that
// is below the SMSG_MAX_MSG_WORST upper bound but larger than the payload
// bytes actually present in vchData.  SecureMsgReceive only checks that the
// 104-byte record header is present before calling SecureMsgValidate, which
// then feeds the declared length to HMAC_Update over a payload pointer past
// the end of the buffer — a heap out-of-bounds read that is reliably caught
// by AddressSanitizer.
//
// Expected: SecureMsgReceive rejects the short packet (returns 1) without
// reading past vchData.  With -fsanitize=address this test aborts with a
// heap-buffer-overflow if the bounds check is missing.

#include <boost/test/unit_test.hpp>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "net.h"
#include "smessage.h"

BOOST_AUTO_TEST_SUITE(SecureMsgTests)

BOOST_AUTO_TEST_CASE(securemsg_receive_rejects_truncated_declared_payload)
{
    CAddress addr;
    CNode node(INVALID_SOCKET, addr, "", true);

    // Packet: 12-byte bunch header + one record header (104 bytes),
    // zero payload bytes actually present.
    const uint32_t SMSG_HDR = 104;
    std::vector<unsigned char> vchData(12 + SMSG_HDR);
    std::memset(vchData.data(), 0, vchData.size());

    const uint32_t nBunch = 1;
    const int64_t bktTime = GetTime();
    const uint32_t declaredPayload = 100; // < SMSG_MAX_MSG_WORST, > 0 bytes present

    std::memcpy(&vchData[0], &nBunch, 4);
    std::memcpy(&vchData[4], &bktTime, 8);

    // Record header: version must be 1 or SecureMsgValidate bails with 4
    // before reaching the HMAC routine.
    std::memcpy(&vchData[12 + 4], "\x01\x00", 2); // version field
    std::memcpy(&vchData[12 + 100], &declaredPayload, 4); // nPayload field

    // The receiver must reject the record because the declared payload is
    // not contained in vchData, and must not read past the buffer end.
    BOOST_CHECK_EQUAL(SecureMsgReceive(&node, vchData), 1);
}

BOOST_AUTO_TEST_SUITE_END()

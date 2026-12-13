// Copyright (c) 2026 The Triangles developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// Regression tests for the JSON-RPC HTTP request reader.
//
// ReadHTTP read the request body with
//
//     stream.read(&vch[0], nLen);
//
// and never checked the stream state. When a client declares
// Content-Length: N and then sends fewer than N bytes (or closes early), the
// read stops short, the vector is left zero-filled past the received bytes,
// and the truncated buffer is handed to the JSON parser as if it were the
// complete request.
//
// These two cases pin that behaviour: a short body must be refused, and a
// complete body must still be read byte-for-byte.

#include <boost/test/unit_test.hpp>
#include <sstream>
#include <string>
#include <vector>

#include "trianglesrpc.h"
#include "util.h"

using namespace std;

// ReadHTTP is defined in trianglesrpc.cpp but not declared in any header.
int ReadHTTP(std::basic_istream<char>& stream, map<string, string>& mapHeadersRet,
             string& strMessageRet);

namespace {

string MakeRequest(const string& declaredLength, const string& body)
{
    ostringstream oss;
    oss << "POST / HTTP/1.1\r\n"
        << "Host: 127.0.0.1\r\n"
        << "Content-Type: application/json\r\n"
        << "Content-Length: " << declaredLength << "\r\n"
        << "Connection: close\r\n"
        << "\r\n"
        << body;
    return oss.str();
}

} // namespace

BOOST_AUTO_TEST_SUITE(RPCHTTPReaderTests)

// A body shorter than the declared Content-Length must be rejected.
BOOST_AUTO_TEST_CASE(readhttp_rejects_short_body)
{
    const string raw = MakeRequest("100", "{\"method\":\"getinfo\"}");
    istringstream stream(raw);

    map<string, string> headers;
    string message;
    int nStatus = ReadHTTP(stream, headers, message);

    BOOST_CHECK(nStatus != 0);
}

// A complete body must still be read correctly.
BOOST_AUTO_TEST_CASE(readhttp_accepts_complete_body)
{
    const string body = "{\"method\":\"getinfo\"}";
    const string raw = MakeRequest(std::to_string(body.size()), body);
    istringstream stream(raw);

    map<string, string> headers;
    string message;
    int nStatus = ReadHTTP(stream, headers, message);

    BOOST_CHECK_EQUAL(nStatus, 0);
    BOOST_CHECK_EQUAL(message, body);
}

BOOST_AUTO_TEST_SUITE_END()

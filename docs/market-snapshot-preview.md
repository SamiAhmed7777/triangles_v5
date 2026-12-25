# TRI market snapshot preview — Classic wallet

Classic's Overview page offers a **read-only explicit file import** for
TRI-MARKET/1 price snapshots. The preview has no default price, no network
calls, does not read secure-message contents, and cannot sign or move funds.
All values are claims from the snapshot producer, not verified trades.

Example (illustration only — this example is not a real TRI market quote):

```json
{
  "version": "TRI-MARKET/1",
  "network": "mainnet",
  "asOf": 1797750000,
  "quotes": {
    "BTC": {"price": "0.00000001", "source": "reference", "tradeCount": 0},
    "ETH": {"price": "0.00003571", "source": "reported-settlement", "tradeCount": 2}
  }
}
```

A price is the quote currency per one TRI. Decimals are strings and are
displayed exactly; floating-point price inputs, zero and negative prices,
leading-zero whole parts, exponents, malformed values and more than 18
digits in either whole or fractional part are rejected. Each omitted pair
is unavailable. The wallet accepts only BTC, ETH and USDT, and uses the
active mainnet/testnet setting. An import cannot silently retain the
previous price after failing. Cancelling the picker retains the prior input.

A snapshot's timestamp is integral Unix seconds, with a 60-second
future tolerance. In raw JSON, timestamps and trade counts must use
unsigned integer tokens (no decimal or exponent notation); duplicate
property names are rejected, including equivalent escaped names. Values older than 3600 seconds are marked STALE within
the 15-second display refresh interval. Reference quotes have zero
reported trades; reported settlement quotes have 1–1,000,000 claimed trades.
Neither source label implies independent chain validation. A snapshot's
claims may be fabricated or reflect low liquidity, even if current.
No conversion estimates are generated from unavailable pairs, and USDT
is not labeled USD. The importer accepts up to 4 KiB per file.

The preview is deliberately not a consensus or transactional feature.
Do not use imported prices automatically as payment quotes or settlement
instructions. A later, separately reviewed component would need to
authenticate the producer and verify settlement/reorganizations independently.

Offline validation:
```sh
c++ -std=c++20 -Wall -Wextra -Werror -Isrc src/test/market_snapshot_tests_main.cpp -o /tmp/tri-market-test
/tmp/tri-market-test
```

When building Classic with `BUILD_QT=ON` and `BUILD_TESTS=ON`,
CTest also includes `market_snapshot_qt_tests` for JSON parser checks.
A full Qt build and manual UI smoke test are required before release.

// Generated from tri7/consensus/params.json; DO NOT EDIT.
#ifndef TRI_GENERATED_CONSENSUS_PARAMS_H
#define TRI_GENERATED_CONSENSUS_PARAMS_H
namespace TRIConsensusParams {
namespace mainnet {
constexpr int TARGET_SPACING = 120;
constexpr int TARGET_TIMESPAN = 1800;
constexpr int STAKE_MIN_AGE = 3600;
constexpr int STAKE_MAX_AGE = 43200;
constexpr int MODIFIER_INTERVAL = 300;
constexpr int COINBASE_MATURITY = 7;
}
namespace testnet {
constexpr int TARGET_SPACING = 60;
constexpr int TARGET_TIMESPAN = 1800;
constexpr int STAKE_MIN_AGE = 600;
constexpr int STAKE_MAX_AGE = 1800;
constexpr int MODIFIER_INTERVAL = 60;
constexpr int COINBASE_MATURITY = 10;
}
}
#endif

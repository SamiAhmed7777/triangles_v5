// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2012 The Bitcoin developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
#ifndef TRIANGLES_INIT_H
#define TRIANGLES_INIT_H

#include "wallet.h"
#include "tor_embed_hooks.h"
#include <memory>

extern std::unique_ptr<CWallet> pwalletMain;
extern std::string strWalletFileName;
void StartShutdown();
void MarkShutdownFailure();
int ShutdownExitCode();
// The armed update handoff needs an acknowledged native chain WAL sync.
void RequireUpdateShutdownDurability();
bool ShutdownCompletedNormally();
bool ShutdownRequested();
void Shutdown(void* parg);
bool AppInit2();
std::string HelpMessage();

#endif


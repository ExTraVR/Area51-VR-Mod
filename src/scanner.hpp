#pragma once
#include "scanner_flow.hpp"
namespace vr::gamestate { struct LoreBox; }
namespace vr::scanner {
Command Update(bool gameplay, bool held, bool polled, int previousKey);
void FinishTerminal();
int ReturnKey();
bool Busy();
bool GetLockedScanBox(gamestate::LoreBox& box);
void LogStats();
}

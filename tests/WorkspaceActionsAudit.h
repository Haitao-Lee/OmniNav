#pragma once

class OmniNav;
class QTemporaryDir;

// Call only with a fresh window after the benchmark's DataManager-only config check,
// before its normal synthetic image import. No device modules, sockets, or ports.
bool verifyWorkspaceActions(OmniNav& source, const QTemporaryDir& scratch);
bool benchmarkWorkspaceIO(OmniNav& source, const QTemporaryDir& scratch);

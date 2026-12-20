#pragma once

#include <cstdint>

namespace readwise {

// Reading positions are fractions in 0..1; a negative value means "unknown".
// Positions closer than this are treated as the same place (about one page).
constexpr float PROGRESS_EPSILON = 0.005f;

enum class ProgressAction : uint8_t {
  InSync = 0,  // nothing to move
  Push = 1,    // send this device's position to Readwise
  Pull = 2,    // jump this device to the Readwise position
};

// Position as 0..10000 basis points, the unit the reader uses for progress.
int progressToBp(float progress);

// True when the local position differs from the position stored at the last
// sync. With no stored position, any progress beyond 0% counts as moved.
bool localProgressMoved(float local, float syncedLocal);

// Decides how to reconcile this device with Readwise after a sync.
//   local        position on this device
//   remote       position on Readwise (<0 when unknown)
//   syncedLocal  local position recorded at the last sync (<0 when unknown)
//   syncedRemote Readwise position recorded at the last sync (<0 when unknown)
// Whoever moved since the last sync wins. When both moved, or there is no
// history, the position further ahead wins so a stale device never rolls
// Readwise backward by accident.
ProgressAction decideProgress(float local, float remote, float syncedLocal, float syncedRemote);

}  // namespace readwise

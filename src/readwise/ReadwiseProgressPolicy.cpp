#include "ReadwiseProgressPolicy.h"

#include <algorithm>
#include <cmath>

namespace readwise {

int progressToBp(const float progress) {
  const float clamped = std::clamp(progress, 0.0f, 1.0f);
  return static_cast<int>(clamped * 10000.0f + 0.5f);
}

bool localProgressMoved(const float local, const float syncedLocal) {
  if (syncedLocal < 0.0f) return progressToBp(local) > 0;
  return progressToBp(local) != progressToBp(syncedLocal);
}

ProgressAction decideProgress(const float local, const float remote, const float syncedLocal,
                              const float syncedRemote) {
  const bool localMoved = localProgressMoved(local, syncedLocal);

  // Nothing known on Readwise: only this device can have something to send.
  if (remote < 0.0f) return localMoved ? ProgressAction::Push : ProgressAction::InSync;

  if (std::fabs(local - remote) < PROGRESS_EPSILON) return ProgressAction::InSync;

  // An older sidecar can have remote without syncedLocal (or vice versa): without both
  // baselines we cannot tell who moved, so prefer whichever side is further ahead.
  if (syncedLocal < 0.0f || syncedRemote < 0.0f) {
    return local > remote ? ProgressAction::Push : ProgressAction::Pull;
  }

  const bool remoteMoved = std::fabs(remote - syncedRemote) >= PROGRESS_EPSILON;

  if (localMoved && !remoteMoved) return ProgressAction::Push;
  if (!localMoved && remoteMoved) return ProgressAction::Pull;
  if (!localMoved && !remoteMoved) return ProgressAction::InSync;
  return local > remote ? ProgressAction::Push : ProgressAction::Pull;
}

}  // namespace readwise

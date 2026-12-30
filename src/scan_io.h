// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <mutex>
#include <shared_mutex>

// A raw label read must finish before a filesystem walk begins. A listing
// during a walk can use cached names and defer any misses to a later poll.
inline std::shared_mutex& ScanIO() {
  static std::shared_mutex gate;
  return gate;
}

inline auto TryLabelRead() {
  return std::unique_lock<std::shared_mutex>(ScanIO(), std::try_to_lock);
}

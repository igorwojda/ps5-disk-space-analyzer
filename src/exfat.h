// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

// exFAT boot sector, BytesPerSectorShift and SectorsPerClusterShift.
// A sector is 512 B to 4 KiB and a cluster is at most 32 MiB.
inline bool ValidExfatShifts(uint8_t sector, uint8_t cluster) {
  return sector >= 9 && sector <= 12 && sector + cluster <= 25;
}

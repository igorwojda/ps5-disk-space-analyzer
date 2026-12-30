// SPDX-License-Identifier: GPL-3.0-or-later
#include "exfat.h"

#include <cassert>

int main() {
  assert(ValidExfatShifts(9, 0));
  assert(ValidExfatShifts(9, 16));
  assert(ValidExfatShifts(12, 13));
  assert(!ValidExfatShifts(8, 0));
  assert(!ValidExfatShifts(13, 0));
  assert(!ValidExfatShifts(12, 14));
  assert(!ValidExfatShifts(9, 32));
  assert(!ValidExfatShifts(255, 255));
}

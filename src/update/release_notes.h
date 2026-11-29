// SPDX-License-Identifier: GPL-3.0-or-later
// What changed in each version, read from the project's GitHub releases for
// the update dialog. Only read: updates are installed by Payload Manager.
#pragma once

#include <string>
#include <vector>

#include "update/update.h"

// The notes of every release after this copy, up to `latest`, newest first.
bool FetchReleaseNotes(const std::string& latest, std::vector<ReleaseNote>* out, std::string* err);

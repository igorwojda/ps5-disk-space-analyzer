// SPDX-License-Identifier: GPL-3.0-or-later
// Updates through Payload Manager's API (127.0.0.1:8084/api/v1/, or
// DSA_PLDMGR=host:port), see itsPLK/ps5-payload-manager PAYLOAD_API.md.
//
// Payload Manager keeps the file that autoload and its own list start, so an
// update through it is what starts after the next restart too.
#pragma once

#include <string>

namespace pldmgr {

// This app's id in the catalogs.
extern const char* const kCatalogId;

// The copy of this app that Payload Manager can update.
struct Copy {
  std::string slot;    // slot key, passed back to Update and Launch
  std::string latest;  // newest version in its catalog, without "v"; empty when it could not be read
};

// How far FindCopy got with Payload Manager.
enum class Reach {
  kDown,      // no answer (not running), or listing its copies failed
  kNoApi,     // it answered, but has no payload API (too old)
  kOff,       // its API is turned off in its settings
  kAnswered,  // it listed its copies of this app
};

// True when Payload Manager runs, its API is on, and it installed this app
// from a catalog it can update from. False otherwise. `refresh` asks for a
// fresh catalog. `reach` (when given) tells why a false return happened:
// kAnswered means it has no copy it can update, not that it could not be asked.
bool FindCopy(bool refresh, Copy* out, Reach* reach = nullptr);

// Replaces the stored file with the catalog's newest version (nothing
// happens when it already has it). `slot` may change; `version` is the
// stored version afterwards, without "v". Waits until it is done.
bool Update(std::string* slot, std::string* version, std::string* err);

// Starts the stored copy. It stops this one when it starts.
bool Launch(const std::string& slot, std::string* err);

}  // namespace pldmgr

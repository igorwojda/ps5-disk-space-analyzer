// SPDX-License-Identifier: GPL-3.0-or-later
#include "update/release_notes.h"

#include <algorithm>

#include "build_info.h"
#include "https.h"
#include "update/json.h"
#include "update/version.h"

namespace {

// Newest releases first.
const char* const kListUrl = "https://api.github.com/repos/igorwojda/ps5-disk-space-analyzer/releases?per_page=30";
const size_t kMaxNotes = 10;           // versions shown in the update dialog
const size_t kMaxBytes = 4 << 20;

}  // namespace

bool FetchReleaseNotes(const std::string& latest, std::vector<ReleaseNote>* out, std::string* err) {
  HttpsRequest req;
  req.max_bytes = kMaxBytes;
  HttpsResponse res;
  if (!HttpsGet(kListUrl, req, &res)) {
    *err = res.error;
    return false;
  }
  const std::string& body = res.body;
  // Each release's fields, its "body" included, come after its "tag_name"
  // and before the next release's.
  std::vector<size_t> tags;
  for (size_t p = body.find("\"tag_name\""); p != std::string::npos; p = body.find("\"tag_name\"", p + 1)) tags.push_back(p);
  for (size_t i = 0; i < tags.size() && out->size() < kMaxNotes; i++) {
    size_t end = i + 1 < tags.size() ? tags[i + 1] : body.size();
    std::string one = body.substr(tags[i], end - tags[i]);
    std::string v = StripV(JsonString(one, "tag_name"));
    if (CompareVersions(v, AppVersion()) <= 0 || CompareVersions(v, latest) > 0) continue;
    std::string text = JsonString(one, "body");
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    out->push_back({v, text});
  }
  std::sort(out->begin(), out->end(),
            [](const ReleaseNote& a, const ReleaseNote& b) { return CompareVersions(a.version, b.version) > 0; });
  return true;
}

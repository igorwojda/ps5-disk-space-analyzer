// SPDX-License-Identifier: GPL-3.0-or-later
// A shareable report of one or more drives: one HTML file with each folder
// tree, the games and the space each takes, that opens in any browser.
#pragma once

#include <ctime>
#include <string>
#include <vector>

#include "games.h"
#include "platform.h"
#include "tree.h"

// One scanned drive.
struct ReportDrive {
  Node* root = nullptr;  // the scanned tree
  Storage storage;       // what was scanned
  time_t scanned = 0;
  // The games counted so far, for the Clean Up list (none: no list).
  const std::vector<GameTotal>* games = nullptr;
};

// One drive's part of a report (JSON). Built as soon as a drive is scanned,
// so its tree can be freed before the next one is scanned.
std::string ReportDriveJson(const ReportDrive& d);

// Asks the name of every game a file or folder in the tree is named by or
// after, so names not known yet are looked up online before the report is
// written (AppGameNames().Pending() says when they are in).
void AskReportNames(Node* root);

// The language a report is shown in. The page carries its own translations,
// as it is opened on a computer without the app.
struct ReportLang {
  std::string code = "en";            // one of the web UI's languages (web/i18n.js)
  std::string dict;                   // its file, web/i18n/<code>.json ("" for English)
  std::vector<std::string> scripts;   // web/server_text.js and web/i18n.js, in that order
};

// The language code asked for ("pl", "pt-BR") when it is one of the web UI's,
// else "en".
std::string ReportLangCode(const std::string& asked);

// The report page: `tmpl` (web/report.html) with the drives and the games
// that have folders on them (`scope`: the drives, in the same order), in the
// language `lang`. `title` names what it covers, in English: "Internal
// storage", "All drives" (the page translates it).
std::string ReportHtml(const std::string& tmpl, const std::string& title, const std::vector<std::string>& drives,
                       const std::vector<Storage>& scope, const std::vector<GameTotal>& games, bool games_ready,
                       const ReportLang& lang);

// "disk-space-report-internal-storage-2026-11-27-1305.html" for the title "Internal storage"
std::string ReportFileName(const std::string& title, time_t t);

// A folder a report can be saved in.
struct ReportTarget {
  std::string name;  // "USB drive 1"
  std::string path;
  std::string kind;  // storage kind, for the hint shown after saving
};

// Where reports can be saved: USB drives and the console's data folder on a
// PS5; any listed storage but the system root on a computer.
std::vector<ReportTarget> ReportTargets(const std::vector<std::string>& extra);

// SPDX-License-Identifier: GPL-3.0-or-later
// Logging and on-screen notifications.
#pragma once

#include <cstddef>
#include <string>

// Writes to stderr (websrv shows it with ?pipe=1) and, on the PS5, to a daily log file
// /data/disk-space-analyzer/log/YYYY-MM-DD.log. LogOpen removes files older than 10 days.
// Each line is synced to disk, so it survives a kernel panic: log before a
// risky step, never in a hot loop. LogOpen also notes when the previous run
// ended without LogClose (a crash or kernel panic).
// Also installs a handler that logs a fatal signal (pc, address, thread).
// `about` goes into the run's first line: version and build ID, before settings and identity lookup.
void LogOpen(const std::string& about);
void LogClose();
// Names the calling thread in its log lines ("scan"); others show "t<n>".
void LogThread(const char* tag);
// The newest log lines, up to `max` bytes, across the daily files ("" off the PS5).
std::string LogText(size_t max);
void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// A PS5 system toast; stderr elsewhere. Use for things the user must see.
void Notify(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// `s` safe to put in a log line: control characters (a new line would fake a
// log line) become '?', and it is cut to `max` bytes. For text from a request.
std::string LogSafe(const std::string& s, size_t max = 200);

// True at most once every `ms` milliseconds per `*last` (0 at first): paces
// progress lines from a long walk, so a crash log shows where it was.
bool LogDue(long long* last, int ms);

// "cpu 52 C, peak memory 18432 KiB": for start and the end of long work, so
// overheating or a leak shows in a crash log.
std::string Health();

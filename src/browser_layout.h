// SPDX-License-Identifier: GPL-3.0-or-later
// Switches the PS5 browser between full screen and its normal window.
#pragma once

#include <string>

// Starts the switch on its own thread: leaves the browser for the home screen,
// patches the browser and opens it again on this app. auto_once: skip it if an
// automatic switch already ran since the payload started (or the console woke
// from rest mode), so a failed patch does not reopen the browser over and over. Returns false when it did not
// start (not on a PS5, a switch is running, or auto_once skipped it).
bool StartBrowserLayout(bool fullscreen, bool auto_once, unsigned short port);

// Full screen on this console, for /api/info: "supported" (true or false),
// "firmware" (this console's, like "13.80") and "newest" (the newest firmware
// the patch supports). "" when not on a PS5.
std::string BrowserFullscreenJson();

// On a firmware the patch does not support, turns a saved Full screen setting
// off in settings.json (it may have been turned on before a firmware update).
// Called once when the payload starts: the firmware only changes across a
// reboot, which starts the payload again.
void TurnOffUnsupportedFullscreen();

// The console woke from rest mode, which opens the browser in a window again:
// allow one more automatic switch.
void BrowserLayoutResumed();

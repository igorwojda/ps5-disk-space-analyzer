// SPDX-License-Identifier: GPL-3.0-or-later
// Switches the PS5 browser between full screen and its normal window.
#pragma once

#include <string>

// Starts the switch on its own thread: leaves the browser for the home screen,
// patches the browser and opens it again on this app. Returns false when it did
// not start (not on a PS5, a switch is running, or an automatic one was refused).
//
// automatic: the page opened in a window with Full Screen on. Each time the
// browser opens in a window again (ShellUI restarted, for example after a
// system language change) it gets a switch. One that fails, or a request within
// a minute of a switch ending (that switch did not take), stops automatic
// switches until the console wakes or the payload restarts, so a patch that
// does not work does not reopen the browser over and over.
bool StartBrowserLayout(bool fullscreen, bool automatic, unsigned short port);

// Full Screen on this console, for /api/info: "supported" (true or false),
// "firmware" (this console's, like "13.80") and "newest" (the newest firmware
// the patch supports). "" when not on a PS5.
std::string BrowserFullscreenJson();

// The console woke from rest mode, which opens the browser in a window again:
// allow automatic switches again.
void BrowserLayoutResumed();

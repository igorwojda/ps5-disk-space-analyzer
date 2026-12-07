// SPDX-License-Identifier: GPL-3.0-or-later
// Remote Management password: with one set, a phone or computer on the network types it
// once, and its browser then keeps a cookie that lets it in from then on. The
// PS5 itself never needs it, and only the PS5 can set or see it.
#pragma once

#include <string>

#include "http.h"

// Saved in settings.json as "password", next to "passwordToken": the random
// value the cookie holds. A new password makes a new token, so every device
// has to type the new one. Deleting settings.json turns the password off.

// The password, or "" when there is none.
std::string WebPassword();

// "" turns it off. False when `pw` is not one: longer than kMaxPassword
// bytes, or with control characters in it.
bool SetWebPassword(const std::string& pw);
const size_t kMaxPassword = 64;

// The request carries the cookie of the current password.
bool SignedIn(const Request& req);

// Checks `pw` against the password. Wrong answers take a second each, one
// at a time, so guessing over the network is slow.
bool CheckWebPassword(const std::string& pw);

// The Set-Cookie line (ending in \r\n) that keeps this device signed in for
// another 400 days. Sent again on every visit, so it never runs out on a
// device that keeps using the app.
std::string SignInCookie();

// The Set-Cookie line that takes the cookie off this device: Log Out.
std::string SignOutCookie();

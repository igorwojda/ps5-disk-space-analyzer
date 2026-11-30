// SPDX-License-Identifier: GPL-3.0-or-later
// A game's own metadata, sce_sys/param.json (PS5) or param.sfo (PS4): read
// from an installed game, a package or a disk image.
#pragma once

#include <string>

// The title in a param.json / param.sfo, or "".
std::string TitleFromParamJson(const std::string& json);
std::string TitleFromParamSfo(const std::string& sfo);

// The title ID a param.json / param.sfo names (titleId / TITLE_ID, else the
// one inside its content ID), or "".
std::string TitleIdFromParamJson(const std::string& json);
std::string TitleIdFromParamSfo(const std::string& sfo);

// "EP9000-PPSA15508_00-ASTROSPLAYROOM00": its second part, "PPSA15508", or "".
std::string TitleIdFromContentId(const std::string& content_id);

// What a param.json describes: "webapp" (a homebrew tile that opens the
// browser on a payload's local web server: deeplinkUri http://127.0.0.1:...),
// "app" (applicationCategoryType not 0: YouTube, Twitch) or "game".
std::string AppKindFromParamJson(const std::string& json);

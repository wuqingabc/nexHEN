/*
Copyright (C) 2026 ItsJokerZz

This program is free software; you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the
Free Software Foundation; either version 3, or (at your option) any
later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; see the file COPYING. If not, see
<http://www.gnu.org/licenses/>.
*/

#pragma once

#include <string>

// Translation entry point for every user-facing string in the ShellUI.
// `en` is the English source text (the gettext-style msgid). When the console
// language is Chinese the matching translation is returned; otherwise `en` is
// returned unchanged, so a missing translation never blanks the UI.

// Translates a single static string. Never returns nullptr.
const char *tr(const char *en);

// Canonical language tag of the console: "zh-CN" (Simplified Chinese),
// "zh-TW" (Traditional Chinese, currently served from the Simplified table)
// or "en". Follows the console language, no manual override.
const char *nexhen_lang();

// Translated "OK,Cancel" confirm phrase for the settings XML `confirm_phrase`
// attribute ("确定,取消" on a Chinese console).
std::string tr_confirm_phrase();

// Serializes the translation table for the JavaScript layer as a JSON object:
// {"lang":"zh-CN","t":{"<english>":"<chinese>", ...}}. The JS side keys off the
// same English source strings, so the table stays a single source of truth.
std::string i18n_table_json();

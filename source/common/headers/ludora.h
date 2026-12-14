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

#include "system.h"

// 鲁哆啦(PS4)标题 ID。
#define LUDORA_TITLE_ID "LUDO00001"

// 鲁哆啦「已安装」判定:内置/扩展 × 用户/系统 appmeta + app 实际安装目录。
// daemon(安装逻辑)与 shellui(菜单文案)共用,单一真源。
inline bool ludora_app_installed() {
  static const char *const dirs[] = {
      "/user/appmeta/" LUDORA_TITLE_ID,
      "/user/appmeta/external/" LUDORA_TITLE_ID,
      "/system_data/priv/appmeta/" LUDORA_TITLE_ID,
      "/system_data/priv/appmeta/external/" LUDORA_TITLE_ID,
      "/user/app/" LUDORA_TITLE_ID,
  };

  for (const char *dir : dirs)
    if (path_exists(dir))
      return true;

  return false;
}

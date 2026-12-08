// [android] Opens the game pack (pack_abi.h, docs/ANDROID.md "The game pack") before the game starts.
#pragma once

#include <string>

namespace sa_android
{
    // Where the pack is: SA_PACK_PATH (SAActivity sets it), else $SA_APP_DIR/pack/libsa_game.so.
    std::string gamePackPath();

    // dlopen()s the pack at `path`, checks it (format, the runtime's ABI id, the game, the executable's sha1) and hands
    // its function table and overlays to the runtime. False with `error` (for the player) when it can't be used; the
    // pack stays loaded once it passed (it is the game's code until the process ends).
    bool loadGamePack(const std::string &path, std::string &error);
}

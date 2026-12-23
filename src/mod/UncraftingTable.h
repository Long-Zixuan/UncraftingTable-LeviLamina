#pragma once

#include "ll/api/mod/NativeMod.h"

namespace uncrafting {

class UncraftingTable {
public:
    static UncraftingTable& getInstance();

    UncraftingTable() : mSelf(*ll::mod::NativeMod::current()) {}

    [[nodiscard]] ll::mod::NativeMod& getSelf() const { return mSelf; }

    bool load();
    bool enable();
    bool disable();

private:
    ll::mod::NativeMod& mSelf;
};

} // namespace uncrafting

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace uncrafting::screen {

/// 一个物品槽的展示数据（type 为空表示空槽）。
struct Slot {
    std::string type; ///< 完整命名空间 id，例如 "minecraft:iron_ingot"；空 = 空槽
    int         count = 0;
    int         damage = 0; ///< 当前耐久损耗值（0 = 满耐久；非耐久物品为 0）

    [[nodiscard]] bool empty() const { return type.empty() || count <= 0; }
};

/// 一张可拆解配方的展示数据。
struct RecipeView {
    std::string          id;          ///< 服务端配方 id，客户端回传用于拆解校验
    int                  resultCount = 1;
    std::array<Slot, 9>  grid;        ///< 3x3 原料，行优先

    [[nodiscard]] nlohmann::json toJson() const;
    [[nodiscard]] static RecipeView fromJson(nlohmann::json const& j);
};

/// 客户端绘制拆解台界面所需的一切。服务端打开/更新时整体下发。
struct Model {
    std::uint32_t         session    = 0;
    std::string           inputType;
    int                   inputCount = 0;
    int                   inputDamage = 0;            ///< 输入槽物品的当前耐久损耗值
    bool                  inputDurabilityBlocked = false; ///< 输入槽物品耐久未满，禁止拆解
    std::vector<RecipeView> recipes;
    std::array<Slot, 36>  inventory; ///< 玩家主背包 + 快捷栏，按槽下标
    Slot                  cursor;    ///< 鼠标手上拿着的物品（服务端权威）

    [[nodiscard]] nlohmann::json toJson() const;
    [[nodiscard]] static Model fromJson(nlohmann::json const& j);
};

} // namespace uncrafting::screen

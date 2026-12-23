#pragma once

#include <array>
#include <string>
#include <vector>

#include "mc/world/item/ItemStack.h"

namespace uncrafting {

/// 拆解台逆向查询：给定一个物品，找出所有“产物等于该物品”的工作台合成配方，并读出其原料。

/// 一格原料（一个 item 类型 + 数量）。
struct Ingredient {
    std::string typeName; ///< 具体物品 id；为空表示空槽。
    int         count = 0;
};

/// 一张可被拆解的配方：拆解 1 份产物（resultCount 个输入物品）得到 3x3 共 9 格原料。
struct UncraftRecipe {
    std::string                recipeId;
    int                        resultCount = 1; ///< 配方产物数量，即“拆解一次”要消耗的输入数量。
    std::array<Ingredient, 9>  grid;             ///< 3x3 原料，行优先（index = row * 3 + col）。
};

/// 找出所有“产物类型 == typeName”的工作台配方（shaped / shapeless），按注册顺序返回。
/// 原料里的物品标签（tag，如 minecraft:planks）会解析成标签里的第一个具体物品；
/// 原版和其他模组的物品都会原样返还（不做命名空间过滤）。
/// 必须在服务端线程调用（需要 Level）。typeName 为空时返回空向量。
[[nodiscard]] std::vector<UncraftRecipe> findUncraftRecipes(std::string const& typeName);

} // namespace uncrafting

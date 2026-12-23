#include "uncrafting/RecipeLookup.h"

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "ll/api/service/Bedrock.h"

#include "mc/world/item/Item.h"
#include "mc/world/item/crafting/Recipe.h"
#include "mc/world/item/crafting/RecipeIngredient.h"
#include "mc/world/item/crafting/Recipes.h"
#include "mc/world/level/Level.h"

namespace uncrafting {

namespace {

// 工作台配方所在的 recipe tag（对应配方 JSON 里的 "tags": ["crafting_table"]）。
constexpr std::string_view kCraftingTag = "crafting_table";

using RecipeMap = std::map<std::string, std::shared_ptr<Recipe>>;

/// 注册在 `tag` 下的配方表，找不到返回 nullptr。
RecipeMap const* recipesFor(Level& level, std::string_view tag) {
    auto& all = *level.getRecipes().mRecipes;
    for (auto const& [key, map] : all) {
        if (key.getString() == tag) return &map;
    }
    return nullptr;
}

/// 把一格原料解析成具体物品 id（含命名空间）。
/// - 具体物品：直接返回其完整 id（原版 `minecraft:*` 或其他模组的 `xxx:*`）。
/// - 物品标签（tag，如 minecraft:planks）：取标签里第一个具体物品。
/// 解析失败返回空字符串。
std::string resolveIngredient(RecipeIngredient const& ing) {
    std::string raw = ing.getRawNameId();
    if (!raw.empty() && raw[0] != '#') {
        return raw; // 具体物品
    }
    // 标签原料：遍历取第一个具体物品。
    std::string name;
    ing.forEachItemUntil([&name](Item const& item, short) {
        name = item.getSerializedName();
        return false; // 取第一个后停止
    });
    return name;
}

} // namespace

std::vector<UncraftRecipe> findUncraftRecipes(std::string const& typeName) {
    std::vector<UncraftRecipe> out;
    if (typeName.empty()) return out;

    auto level = ll::service::getLevel();
    if (!level) return out;

    auto const* recipes = recipesFor(*level, kCraftingTag);
    if (!recipes) return out;

    for (auto const& [id, recipe] : *recipes) {
        if (!recipe) continue;

        auto const& results = recipe->getResultItems();
        if (results.empty()) continue;
        std::string const resultType = results[0].getTypeName();
        if (resultType != typeName) continue;

        int resultCount = static_cast<int>(results[0].mCount);
        if (resultCount <= 0) resultCount = 1;

        UncraftRecipe r;
        r.recipeId    = recipe->mRecipeId;
        r.resultCount = resultCount;

        for (int y = 0; y < 3; ++y) {
            for (int x = 0; x < 3; ++x) {
                auto const& ing  = recipe->getIngredient(x, y);
                std::string item = resolveIngredient(ing);
                if (item.empty() || item == "minecraft:air") {
                    continue; // 空槽 / 空气 / 解析失败
                }
                int count = static_cast<int>(ing.mStackSize);
                if (count <= 0) count = 1;
                r.grid[y * 3 + x] = Ingredient{std::move(item), count};
            }
        }

        bool any = false;
        for (auto const& g : r.grid) {
            if (!g.typeName.empty()) {
                any = true;
                break;
            }
        }
        if (!any) continue;

        out.push_back(std::move(r));
    }
    return out;
}

} // namespace uncrafting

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

#include "uncrafting/DebugLog.h"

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
/// - 具体物品：返回其完整 id（原版 `minecraft:*` 或其他模组的 `xxx:*`）。
/// - 物品标签（tag，如 minecraft:planks）：取标签里第一个具体物品。
/// 一律通过 Item::getSerializedName() 取完整命名空间 id，避免 getRawNameId() 对第三方模组物品返回短名/空串导致缺失。
/// 解析失败返回空字符串。
std::string resolveIngredient(RecipeIngredient const& ing) {
    std::string name;
    ing.forEachItemUntil([&name](Item const& item, short) {
        name = item.getSerializedName();
        return true; // forEachItemUntil：返回 true 表示停止（取第一个）
    });
    return name;
}

// ---- 第三方模组个例：ProjectE 的「贤者之石」 ----
// projecte:transmutation_table 的配方里 projecte:philosophers_stone 是催化剂
// （ProjectE 把它当作「不消耗」的材料：合成时消耗出去会立刻还给玩家）。
// 拆解转换桌时这份催化剂不应该被返还，否则可以白嫖贤者之石；
// 所以按物品 id 字符串特判，把这一格从拆解结果里剔除。纯字符串匹配，不依赖 ProjectE 的代码/API。
constexpr std::string_view kProjectETransmutationTable = "projecte:transmutation_table";
constexpr std::string_view kProjectEPhilosophersStone  = "projecte:philosophers_stone";

void patchProjectESpecial(std::string_view resultType, std::array<Ingredient, 9>& grid) {
    if (resultType != kProjectETransmutationTable) return;

    for (auto& g : grid) {
        if (g.typeName != kProjectEPhilosophersStone) continue;
        g = Ingredient{}; // 催化剂：拆解不返还
        debugLog("uncrafting: {} 的配方剔除 {}", resultType, kProjectEPhilosophersStone);
    }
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

        // 第三方模组个例补丁（ProjectE 的贤者之石催化剂）。
        patchProjectESpecial(resultType, r.grid);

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

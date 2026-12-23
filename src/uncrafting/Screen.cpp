#include "uncrafting/Screen.h"

#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "uncrafting/Common.h"
#include "uncrafting/RecipeLookup.h"
#include "uncrafting/UiRender.h"

#include "ll/api/service/TargetedBedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/gui/GuiData.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/input/RectangleArea.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"

namespace uncrafting::screen {

using uncrafting::ui::Rect;
using uncrafting::ui::c;
using uncrafting::ui::drawText;
using uncrafting::ui::drawTexture;
using uncrafting::ui::queueItem;
using uncrafting::ui::flushItems;

namespace {

struct State {
    bool   open   = false;
    Player* player = nullptr;

    // 输入槽（虚拟槽：物品从玩家背包取出，暂存在这里）。
    std::string inputType;
    int         inputCount = 0;

    // 当前输入物品的所有可拆解配方，以及当前页。
    std::vector<UncraftRecipe> recipes;
    int                        page = 0;

    // 玩家背包快照（服务端线程填充，渲染线程只读）。
    std::string invStacks[kPlayerInventorySlots];
    int         invCounts[kPlayerInventorySlots];

    // 布局矩形（渲染时填充，点击命中用）。
    Rect inputRect;
    Rect arrowRect;
    Rect outputRects[kOutputSlots];
    Rect prevRect;
    Rect nextRect;
    Rect invRects[kPlayerInventorySlots];

    bool wantGrabMouse = false;
};

std::mutex gMutex;
State      g;

struct Action {
    enum class Type { PutInput, TakeInput, TakeOutput, Close };
    Type type;
    int  slot = -1;
};

std::mutex          gActionMutex;
std::vector<Action> gActions;

void queueAction(Action a) {
    std::lock_guard lock{gActionMutex};
    gActions.push_back(std::move(a));
}

// ---- 服务端线程辅助 ----

void addStack(std::string const& typeName, int count) {
    if (count <= 0 || typeName.empty()) return;
    ItemStack stack;
    stack.reinit(typeName, count, 0);
    auto& inv = g.player->getInventory();
    if (!inv.add(stack)) {
        g.player->drop(stack, false);
    }
}

void rebuildSnapshot() {
    if (g.player == nullptr) return;
    auto& inv = g.player->getInventory();
    for (int i = 0; i < kPlayerInventorySlots; ++i) {
        auto const& st = inv.getItem(i);
        g.invStacks[i] = st.isNull() ? std::string{} : st.getTypeName();
        g.invCounts[i] = st.isNull() ? 0 : static_cast<int>(st.mCount);
    }
}

void recomputeRecipes() {
    if (g.inputType.empty()) {
        g.recipes.clear();
        g.page = 0;
        return;
    }
    g.recipes = findUncraftRecipes(g.inputType);
    if (g.page >= static_cast<int>(g.recipes.size())) g.page = 0;
}

/// 把输入槽整叠物品放回玩家背包（合并 / 空位，塞不下则掉落）。
void returnInputToInventory() {
    if (g.inputType.empty() || g.inputCount <= 0) return;
    addStack(g.inputType, g.inputCount);
    g.inputType.clear();
    g.inputCount = 0;
}

void doPutInput(int slot) {
    if (slot < 0 || slot >= kPlayerInventorySlots) return;
    auto& inv = g.player->getInventory();
    auto const& st = inv.getItem(slot);
    if (st.isNull()) return;

    std::string type  = st.getTypeName();
    int         count = static_cast<int>(st.mCount);

    if (g.inputType.empty()) {
        inv.setItem(slot, ItemStack{});
        g.inputType  = std::move(type);
        g.inputCount = count;
    } else {
        // 交换：旧输入放回这个背包格，点击的物品进入输入槽。
        ItemStack old;
        old.reinit(g.inputType, g.inputCount, 0);
        inv.setItem(slot, old);
        g.inputType  = std::move(type);
        g.inputCount = count;
    }
    g.player->refreshInventory();
    recomputeRecipes();
}

void doTakeInput() {
    returnInputToInventory();
    g.player->refreshInventory();
    recomputeRecipes();
}

void doTakeOutput(int slot) {
    if (slot < 0 || slot >= kOutputSlots) return;
    if (g.page < 0 || g.page >= static_cast<int>(g.recipes.size())) return;
    auto const& rec = g.recipes[static_cast<std::size_t>(g.page)];

    // 输入数量必须达到“拆解一次”所需的产物数量。
    if (g.inputCount < rec.resultCount) return;

    // 消耗输入。
    g.inputCount -= rec.resultCount;
    if (g.inputCount <= 0) {
        g.inputType.clear();
        g.inputCount = 0;
    }

    // 一次性返还全部原料。
    for (auto const& ing : rec.grid) {
        if (ing.typeName.empty()) continue;
        addStack(ing.typeName, ing.count);
    }

    g.player->refreshInventory();
    recomputeRecipes();
}

void doClose() {
    returnInputToInventory();
    if (g.player != nullptr) g.player->refreshInventory();
    g.open       = false;
    g.player     = nullptr;
    g.recipes.clear();
    g.page       = 0;
    g.wantGrabMouse = true;
}

} // namespace

void open(Player& player) {
    std::lock_guard lock{gMutex};
    g.open       = true;
    g.player     = &player;
    g.inputType.clear();
    g.inputCount = 0;
    g.recipes.clear();
    g.page       = 0;
    g.wantGrabMouse = false;
    rebuildSnapshot();
}

void close() {
    std::lock_guard lock{gMutex};
    if (!isOpen()) {
        g.wantGrabMouse = true;
        return;
    }
    doClose();
}

void requestClose() {
    queueAction({Action::Type::Close, -1});
}

bool isOpen() {
    return g.open && g.player != nullptr;
}

void setMousePos(float x, float y) {
    (void)x;
    (void)y;
}

void render(MinecraftUIRenderContext& ctx) {
    {
        std::lock_guard lock{gMutex};
        if (!isOpen()) {
            if (g.wantGrabMouse) {
                if (auto cl = ll::service::getClientInstance()) {
                    cl->grabMouse();
                }
                g.wantGrabMouse = false;
            }
            return;
        }
        g.wantGrabMouse = false;
        if (auto cl = ll::service::getClientInstance()) {
            cl->releaseMouse();
        }
    }

    std::lock_guard lock{gMutex};

    auto gui = ctx.mClient.getGuiData();
    auto sz  = gui->mScreenSizeData->clientUIScreenSize;
    float sw = sz->x;
    float sh = sz->y;

    // ---- 统一布局：槽位全部按 cell 网格对齐，整体居中 ----
    float const cell   = 20.f;   // 槽位边长
    float const gap    = 6.f;    // 元素间距
    float const arrowW = 22.f;   // 原版箭头纹理宽
    float const arrowH = 15.f;   // 原版箭头纹理高

    float const invW   = 9.f * cell;   // 背包最宽（180），决定整体宽度
    float const topH   = 3.f * cell;   // 输入/输出顶部区域高度（60）
    float const btnH   = 22.f;         // 翻页按钮高度
    float const invH   = 4.f * cell;   // 背包 4 行（80）
    float const totalH = topH + 14.f + btnH + 8.f + 14.f + 4.f + invH; // 202

    float const ox = (sw - invW) / 2.f;   // 左缘（背包/整体对齐）
    float const oy = (sh - totalH) / 2.f; // 顶缘

    // 半透明遮罩
    ctx.fillRectangle(RectangleArea{0.f, sw, 0.f, sh}, c(0.f, 0.f, 0.f, 0.75f), 0.75f);
    ctx.flushImages(c(1.f, 1.f, 1.f, 1.f), 1.f, HashedString{"ui_fillColor"});

    // 灰色背景面板（灰底，和原版工作台一致）
    ctx.fillRectangle(RectangleArea{ox - 24.f, ox + invW + 24.f, oy - 24.f, oy + totalH + 24.f}, c(0.45f, 0.45f, 0.45f, 0.95f), 0.95f);
    ctx.flushImages(c(1.f, 1.f, 1.f, 1.f), 1.f, HashedString{"ui_fillColor"});

    drawText(ctx, "拆解台", ox, oy - 16.f, 1.4f, c(1.f, 1.f, 1.f, 1.f));

    // ---- 输入槽（左）+ 箭头 + 输出 3x3（右）----
    g.inputRect = {ox, oy, cell, cell};
    g.arrowRect = {ox + cell + gap, oy + cell / 2.f - arrowH / 2.f, arrowW, arrowH};
    float const gx = ox + cell + gap + arrowW + gap;
    float const gy = oy;
    for (int i = 0; i < kOutputSlots; ++i) {
        int col = i % 3;
        int row = i / 3;
        g.outputRects[i] = {gx + static_cast<float>(col) * cell, gy + static_cast<float>(row) * cell, cell, cell};
    }

    // 槽位底色（深灰，与输入/输出网格严格对齐）
    ctx.fillRectangle(
        RectangleArea{g.inputRect.x, g.inputRect.right(), g.inputRect.y, g.inputRect.bottom()},
        c(0.20f, 0.20f, 0.20f, 0.95f),
        0.95f
    );
    for (int i = 0; i < kOutputSlots; ++i) {
        Rect const& r = g.outputRects[i];
        ctx.fillRectangle(RectangleArea{r.x, r.right(), r.y, r.bottom()}, c(0.20f, 0.20f, 0.20f, 0.95f), 0.95f);
    }
    ctx.flushImages(c(1.f, 1.f, 1.f, 1.f), 1.f, HashedString{"ui_fillColor"});

    // 简单箭头（输入 → 输出）
    drawText(ctx, ">", g.arrowRect.x + 6.f, g.arrowRect.y + 2.f, 1.2f, c(1.f, 1.f, 1.f, 1.f));

    // 标签
    drawText(ctx, "输入", ox, oy + topH + 4.f, 1.f, c(0.85f, 0.85f, 0.85f, 1.f));
    drawText(ctx, "输出", gx, gy + topH + 4.f, 1.f, c(0.85f, 0.85f, 0.85f, 1.f));

    // ---- 翻页按钮（位于输出网格下方）----
    g.prevRect = {gx, oy + topH + 14.f, 26.f, btnH};
    g.nextRect = {gx + 30.f, oy + topH + 14.f, 26.f, btnH};
    if (g.recipes.size() > 1) {
        ctx.fillRectangle(
            RectangleArea{g.prevRect.x, g.prevRect.right(), g.prevRect.y, g.prevRect.bottom()},
            c(0.20f, 0.20f, 0.20f, 0.95f),
            0.95f
        );
        ctx.fillRectangle(
            RectangleArea{g.nextRect.x, g.nextRect.right(), g.nextRect.y, g.nextRect.bottom()},
            c(0.20f, 0.20f, 0.20f, 0.95f),
            0.95f
        );
        drawText(ctx, "<", g.prevRect.x + 9.f, g.prevRect.y + 4.f, 1.2f, c(1.f, 1.f, 1.f, 1.f));
        drawText(ctx, ">", g.nextRect.x + 9.f, g.nextRect.y + 4.f, 1.2f, c(1.f, 1.f, 1.f, 1.f));
    }

    // ---- 状态 / 配方信息 ----
    std::string status;
    if (g.inputType.empty()) {
        status = "把物品放入输入槽";
    } else if (g.recipes.empty()) {
        status = "该物品没有可拆解的配方";
    } else {
        auto const& rec = g.recipes[static_cast<std::size_t>(g.page)];
        int times = g.inputCount / rec.resultCount;
        if (times <= 0) {
            status = "配方 " + std::to_string(g.page + 1) + "/" + std::to_string(g.recipes.size())
                   + " · 需要 " + std::to_string(rec.resultCount) + " 个才能拆解（当前 " + std::to_string(g.inputCount) + " 个）";
        } else {
            status = "配方 " + std::to_string(g.page + 1) + "/" + std::to_string(g.recipes.size())
                   + " · 可拆解 " + std::to_string(times) + " 次";
        }
    }
    drawText(ctx, status, gx, oy + topH + 14.f + btnH + 8.f, 1.f, c(0.9f, 0.9f, 0.9f, 1.f));

    // ---- 玩家背包 36 格（与整体左缘对齐）----
    float const iy = oy + topH + 14.f + btnH + 8.f + 14.f + 4.f;
    for (int slot = 0; slot < kPlayerInventorySlots; ++slot) {
        int col = slot % 9;
        int row = slot / 9;
        g.invRects[slot] = {ox + static_cast<float>(col) * cell, iy + static_cast<float>(row) * cell, cell, cell};
    }
    ctx.flushImages(c(1.f, 1.f, 1.f, 1.f), 1.f, HashedString{"ui_fillColor"});

    // ---- 排队 item 图标 ----
    if (!g.inputType.empty()) {
        queueItem(g.inputType, g.inputRect.x + 2.f, g.inputRect.y + 2.f, 1.f);
    }
    if (g.page >= 0 && g.page < static_cast<int>(g.recipes.size())) {
        auto const& rec = g.recipes[static_cast<std::size_t>(g.page)];
        for (int i = 0; i < kOutputSlots; ++i) {
            auto const& ing = rec.grid[static_cast<std::size_t>(i)];
            if (ing.typeName.empty()) continue;
            Rect const& r = g.outputRects[i];
            queueItem(ing.typeName, r.x + 2.f, r.y + 2.f, 1.f);
        }
    }
    for (int slot = 0; slot < kPlayerInventorySlots; ++slot) {
        if (g.invStacks[slot].empty()) continue;
        queueItem(g.invStacks[slot], g.invRects[slot].x + 2.f, g.invRects[slot].y + 2.f, 1.f);
    }
    flushItems(ctx);

    // ---- 数量文字 ----
    if (!g.inputType.empty() && g.inputCount > 1) {
        drawText(ctx, std::to_string(g.inputCount), g.inputRect.x + g.inputRect.w - 8.f, g.inputRect.y + g.inputRect.h - 10.f, 1.f, c(1.f, 1.f, 1.f, 1.f));
    }
    if (g.page >= 0 && g.page < static_cast<int>(g.recipes.size())) {
        auto const& rec = g.recipes[static_cast<std::size_t>(g.page)];
        for (int i = 0; i < kOutputSlots; ++i) {
            auto const& ing = rec.grid[static_cast<std::size_t>(i)];
            if (ing.typeName.empty() || ing.count <= 1) continue;
            Rect const& r = g.outputRects[i];
            drawText(ctx, std::to_string(ing.count), r.x + r.w - 8.f, r.y + r.h - 10.f, 1.f, c(1.f, 1.f, 1.f, 1.f));
        }
    }
    for (int slot = 0; slot < kPlayerInventorySlots; ++slot) {
        if (g.invCounts[slot] <= 1) continue;
        Rect const& r = g.invRects[slot];
        drawText(ctx, std::to_string(g.invCounts[slot]), r.x + r.w - 8.f, r.y + r.h - 10.f, 1.f, c(1.f, 1.f, 1.f, 1.f));
    }

    ctx.flushText(0.f, std::nullopt);
}

void onMouseDown(float x, float y, bool shift) {
    (void)shift;
    std::lock_guard lock{gMutex};
    if (!isOpen()) return;

    // 翻页按钮。
    if (g.recipes.size() > 1) {
        if (g.prevRect.contains(x, y)) {
            g.page = (g.page - 1 + static_cast<int>(g.recipes.size())) % static_cast<int>(g.recipes.size());
            return;
        }
        if (g.nextRect.contains(x, y)) {
            g.page = (g.page + 1) % static_cast<int>(g.recipes.size());
            return;
        }
    }

    // 输入槽：把物品放回背包。
    if (!g.inputType.empty() && g.inputRect.contains(x, y)) {
        queueAction({Action::Type::TakeInput, -1});
        return;
    }

    // 输出槽：拆解一次（取走全部原料）。
    for (int i = 0; i < kOutputSlots; ++i) {
        if (!g.outputRects[i].contains(x, y)) continue;
        if (g.page >= 0 && g.page < static_cast<int>(g.recipes.size())) {
            auto const& rec = g.recipes[static_cast<std::size_t>(g.page)];
            if (!rec.grid[static_cast<std::size_t>(i)].typeName.empty()) {
                queueAction({Action::Type::TakeOutput, i});
            }
        }
        return;
    }

    // 背包格：放入输入槽。
    for (int slot = 0; slot < kPlayerInventorySlots; ++slot) {
        if (g.invRects[slot].contains(x, y) && !g.invStacks[slot].empty()) {
            queueAction({Action::Type::PutInput, slot});
            return;
        }
    }
}

void onMouseUp(float x, float y) {
    (void)x;
    (void)y;
}

void tick() {
    std::vector<Action> actions;
    {
        std::lock_guard lock{gActionMutex};
        actions.swap(gActions);
    }
    if (actions.empty()) return;

    std::lock_guard lock{gMutex};
    if (!isOpen() || g.player == nullptr) return;

    for (auto& a : actions) {
        switch (a.type) {
        case Action::Type::PutInput:  doPutInput(a.slot);  break;
        case Action::Type::TakeInput: doTakeInput();       break;
        case Action::Type::TakeOutput: doTakeOutput(a.slot); break;
        case Action::Type::Close:     doClose();           break;
        }
        if (!isOpen()) break;
    }
    if (isOpen()) rebuildSnapshot();
}

void closeFor(Player& player) {
    std::lock_guard lock{gMutex};
    if (g.player == &player) {
        doClose();
    }
}

void closeAll() {
    close();
}

} // namespace uncrafting::screen

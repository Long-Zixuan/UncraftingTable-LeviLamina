#include "uncrafting/Screen.h"

#include <algorithm>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "uncrafting/Common.h"
#include "uncrafting/RecipeLookup.h"
#include "uncrafting/UiRender.h"

#include "ll/api/i18n/I18n.h"
#include "ll/api/service/TargetedBedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/gui/GuiData.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/input/RectangleArea.h"
#include "mc/entity/components/ClientInputLockComponent.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"

namespace uncrafting::screen {

using uncrafting::ui::Rect;
using uncrafting::ui::c;
using uncrafting::ui::drawText;
using uncrafting::ui::drawTexture;
using uncrafting::ui::measureText;
using uncrafting::ui::queueItem;
using uncrafting::ui::flushItems;

namespace {

// ---- i18n 帮助 ----
std::string tr(std::string_view key) {
    std::string_view v = ll::i18n::getInstance().get(key, ll::i18n::getDefaultLocaleCode());
    return v.empty() ? std::string{key} : std::string{v};
}

std::string replaceAll(std::string s, std::string_view token, std::string_view value) {
    size_t pos = 0;
    while ((pos = s.find(token, pos)) != std::string::npos) {
        s.replace(pos, token.size(), value);
        pos += value.size();
    }
    return s;
}

/// 带 4 个 {0}~{3} 占位符的翻译。
std::string trf(std::string_view key, int a, int b, int c, int d) {
    std::string s = tr(key);
    s = replaceAll(std::move(s), "{0}", std::to_string(a));
    s = replaceAll(std::move(s), "{1}", std::to_string(b));
    s = replaceAll(std::move(s), "{2}", std::to_string(c));
    s = replaceAll(std::move(s), "{3}", std::to_string(d));
    return s;
}

/// 锁定/解锁本地玩家的游戏内输入（UI 打开时禁用移动/视角，等同原版开物品栏）。
/// 直接操作 ClientInputLockComponent 位集（setLockCategory / setInGameInputEnabled 未导出）。
void setPlayerInputLock(bool locked) {
    auto client = ll::service::getClientInstance();
    if (client == nullptr) return;
    auto* lp = client->getLocalPlayer();
    if (lp == nullptr) return;
    auto lock = lp->getEntityContext().tryGetComponent<ClientInputLockComponent>();
    if (!lock) return;
    auto& locks = lock->mClientInputLocks.get();
    auto& cats  = lock->mActiveCategories.get();
    auto  setType = [&](ClientInputLockType t) { locks.mContainer.set(static_cast<size_t>(t), locked); };
    auto  setCat  = [&](ClientInputLockCategory c) { cats.mContainer.set(static_cast<size_t>(c), locked); };
    setType(ClientInputLockType::Move);
    setType(ClientInputLockType::Jump);
    setType(ClientInputLockType::Sneak);
    setType(ClientInputLockType::MoveLeft);
    setType(ClientInputLockType::MoveRight);
    setType(ClientInputLockType::MoveForward);
    setType(ClientInputLockType::MoveBackward);
    setType(ClientInputLockType::FreeLook);
    setCat(ClientInputLockCategory::Movement);
    setCat(ClientInputLockCategory::LateralMovement);
    setCat(ClientInputLockCategory::Jump);
    setCat(ClientInputLockCategory::Sneak);
    setCat(ClientInputLockCategory::Camera);
    setCat(ClientInputLockCategory::MoveForward);
    setCat(ClientInputLockCategory::MoveBackward);
    setCat(ClientInputLockCategory::MoveLeft);
    setCat(ClientInputLockCategory::MoveRight);
}

// 文字颜色 #4c4c4c。
inline mce::Color kTextColor() { return c(0.298f, 0.298f, 0.298f, 1.f); }
/// 数量文字用白色。
inline mce::Color kCountColor() { return c(1.f, 1.f, 1.f, 1.f); }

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
    g.open   = false;
    g.player = nullptr;
    g.recipes.clear();
    g.page   = 0;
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
    rebuildSnapshot();
}

void close() {
    std::lock_guard lock{gMutex};
    if (!isOpen()) return;
    doClose();
}

void requestClose() {
    {
        std::lock_guard lock{gMutex};
        // 立即关闭（渲染线程）：让鼠标抓取/输入锁立刻释放，不等服务端 tick。
        if (g.open) {
            g.open = false;
        }
    }
    // 服务端 tick 归还输入槽物品并清理状态。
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
        bool const open = isOpen();

        // 打开/关闭切换时：管理鼠标抓取 + 玩家输入锁。
        static bool sLastOpen = false;
        if (open != sLastOpen) {
            sLastOpen = open;
            if (open) {
                if (auto cl = ll::service::getClientInstance()) {
                    if (cl->getMouseGrabbed()) cl->releaseMouse();
                }
                setPlayerInputLock(true);
            } else {
                if (auto cl = ll::service::getClientInstance()) {
                    // 仅当回到游戏画面（没有其它系统 UI）时才重新抓鼠。
                    if (cl->isInWorldAndNotShowingAnyMenuScreens() && !cl->getMouseGrabbed()) {
                        cl->grabMouse();
                    }
                }
                setPlayerInputLock(false);
            }
        } else if (open) {
            if (auto cl = ll::service::getClientInstance()) {
                if (cl->getMouseGrabbed()) cl->releaseMouse();
            }
        }

        if (!open) return;
    }

    std::lock_guard lock{gMutex};

    auto gui = ctx.mClient.getGuiData();
    auto sz  = gui->mScreenSizeData->clientUIScreenSize;
    float sw = sz->x;
    float sh = sz->y;

    // ---- 背景贴图 175x164，整体居中缩放 ----
    float const s  = std::clamp(std::min(sw / 260.f, sh / 240.f), 0.5f, 2.5f);
    float const bw = 175.f * s;
    float const bh = 164.f * s;
    float const bx = (sw - bw) / 2.f;
    float const by = (sh - bh) / 2.f;

    // UI 周围半透明黑遮罩（能看到游戏画面）
    ctx.fillRectangle(RectangleArea{0.f, sw, 0.f, sh}, c(0.f, 0.f, 0.f, 0.5f), 0.5f);
    ctx.flushImages(c(1.f, 1.f, 1.f, 1.f), 1.f, HashedString{"ui_fillColor"});

    // 背景图（原版工作台风格，槽位已在图里）
    drawTexture(ctx, "textures/ui/uncrafting_table", {bx, by, bw, bh});

    // ---- 槽位与背景图对齐 ----
    // 输入槽：大槽 24x24，位于背景图 (31,30)
    g.inputRect = {bx + 31.f * s, by + 30.f * s, 24.f * s, 24.f * s};
    // 输出 3x3：16x16，位于背景图 (104,16)，间距 18
    for (int i = 0; i < kOutputSlots; ++i) {
        int col = i % 3;
        int row = i / 3;
        g.outputRects[i] = {bx + (104.f + static_cast<float>(col) * 18.f) * s,
                            by + (16.f + static_cast<float>(row) * 18.f) * s,
                            16.f * s,
                            16.f * s};
    }
    // 玩家背包 36 格：16x16，位于背景图 (8,83)，第 4 行（快捷栏）y=141
    {
        static constexpr float kRowY[4] = {83.f, 101.f, 119.f, 141.f};
        for (int slot = 0; slot < kPlayerInventorySlots; ++slot) {
            int col = slot % 9;
            int row = slot / 9;
            g.invRects[slot] = {bx + (8.f + static_cast<float>(col) * 18.f) * s,
                                by + kRowY[row] * s,
                                16.f * s,
                                16.f * s};
        }
    }

    // ---- 标题 ----
    drawText(ctx, tr("uncrafting.ui.title"), bx + 8.f * s, by + 4.f * s, 0.9f * s, kTextColor());

    // ---- 翻页按钮（背景图网格下方）----
    g.prevRect = {bx + 104.f * s, by + 70.f * s, 15.f * s, 15.f * s};
    g.nextRect = {bx + 140.f * s, by + 70.f * s, 15.f * s, 15.f * s};
    if (g.recipes.size() > 1) {
        drawText(ctx, "<", g.prevRect.x + 4.f * s, g.prevRect.y + 2.f * s, 0.9f * s, kTextColor());
        drawText(ctx, ">", g.nextRect.x + 4.f * s, g.nextRect.y + 2.f * s, 0.9f * s, kTextColor());
    }

    // ---- 状态 / 配方信息 ----
    std::string status;
    if (g.inputType.empty()) {
        status = tr("uncrafting.ui.empty_hint");
    } else if (g.recipes.empty()) {
        status = tr("uncrafting.ui.no_recipe");
    } else {
        auto const& rec = g.recipes[static_cast<std::size_t>(g.page)];
        int times = g.inputCount / rec.resultCount;
        if (times <= 0) {
            status = trf("uncrafting.ui.need_more", g.page + 1, static_cast<int>(g.recipes.size()), rec.resultCount, g.inputCount);
        } else {
            status = trf("uncrafting.ui.can_uncraft", g.page + 1, static_cast<int>(g.recipes.size()), times, 0);
        }
    }
    drawText(ctx, status, bx + 8.f * s, by + 71.f * s, 0.6f * s, kTextColor());

    // ---- 排队 item 图标 ----
    if (!g.inputType.empty()) {
        queueItem(g.inputType, g.inputRect.x, g.inputRect.y, 1.5f * s);
    }
    if (g.page >= 0 && g.page < static_cast<int>(g.recipes.size())) {
        auto const& rec = g.recipes[static_cast<std::size_t>(g.page)];
        for (int i = 0; i < kOutputSlots; ++i) {
            auto const& ing = rec.grid[static_cast<std::size_t>(i)];
            if (ing.typeName.empty()) continue;
            queueItem(ing.typeName, g.outputRects[i].x, g.outputRects[i].y, s);
        }
    }
    for (int slot = 0; slot < kPlayerInventorySlots; ++slot) {
        if (g.invStacks[slot].empty()) continue;
        queueItem(g.invStacks[slot], g.invRects[slot].x, g.invRects[slot].y, s);
    }
    flushItems(ctx);

    // ---- 数量文字（右下角、右对齐、白色）----
    auto drawCount = [&](std::string const& n, Rect const& r) {
        float const sc = 0.8f * s;
        float const tw = measureText(ctx, n, sc);
        drawText(ctx, n, r.right() - tw - 2.f * s, r.bottom() - 9.f * s, sc, kCountColor());
    };
    if (!g.inputType.empty() && g.inputCount > 1) {
        drawCount(std::to_string(g.inputCount), g.inputRect);
    }
    if (g.page >= 0 && g.page < static_cast<int>(g.recipes.size())) {
        auto const& rec = g.recipes[static_cast<std::size_t>(g.page)];
        for (int i = 0; i < kOutputSlots; ++i) {
            auto const& ing = rec.grid[static_cast<std::size_t>(i)];
            if (ing.typeName.empty() || ing.count <= 1) continue;
            drawCount(std::to_string(ing.count), g.outputRects[i]);
        }
    }
    for (int slot = 0; slot < kPlayerInventorySlots; ++slot) {
        if (g.invCounts[slot] <= 1) continue;
        drawCount(std::to_string(g.invCounts[slot]), g.invRects[slot]);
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

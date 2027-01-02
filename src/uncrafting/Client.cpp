#ifdef UT_CLIENT

#include "uncrafting/Client.h"

#include <algorithm>
#include <ctime>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/client/ClientExitLevelEvent.h"
#include "ll/api/event/input/KeyInputEvent.h"
#include "ll/api/event/input/MouseInputEvent.h"
#include "ll/api/event/render/UIRenderEvent.h"
#include "ll/api/event/world/ClientLevelTickEvent.h"
#include "ll/api/i18n/I18n.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/mod/NativeMod.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/service/TargetedBedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/gui/GuiData.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/input/MouseAction.h"
#include "mc/deps/input/RectangleArea.h"
#include "mc/entity/components/ClientInputLockComponent.h"
#include "mc/network/NetEventCallback.h"
#include "mc/network/ServerNetworkHandler.h"

#include "uncrafting/Common.h"
#include "uncrafting/DebugLog.h"
#include "uncrafting/Packets.h"
#include "uncrafting/ScreenModel.h"
#include "uncrafting/UiRender.h"

#include <windows.h>
#include <shellapi.h>

#pragma comment(lib, "shell32")

namespace uncrafting::client {

namespace {

using uncrafting::ui::Rect;

// ---- 日志 ----
ll::io::Logger& log() {
    static auto* logger = [] {
        auto mod = ll::mod::NativeMod::current();
        return mod ? &mod->getLogger() : nullptr;
    }();
    return *logger;
}

// ---- i18n ----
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

std::string trf(std::string_view key, int a, int b, int c, int d) {
    std::string s = tr(key);
    s = replaceAll(std::move(s), "{0}", std::to_string(a));
    s = replaceAll(std::move(s), "{1}", std::to_string(b));
    s = replaceAll(std::move(s), "{2}", std::to_string(c));
    s = replaceAll(std::move(s), "{3}", std::to_string(d));
    return s;
}

// ---- 输入锁（等同原版开物品栏）----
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

inline mce::Color kTextColor() { return uncrafting::ui::c(0.298f, 0.298f, 0.298f, 1.f); }
inline mce::Color kCountColor() { return uncrafting::ui::c(1.f, 1.f, 1.f, 1.f); }
inline mce::Color kFestivalTitleColor() { return uncrafting::ui::c(1.f, 0.88f, 0.52f, 1.f); }
inline mce::Color kFestivalTextColor() { return uncrafting::ui::c(1.f, 0.93f, 0.72f, 1.f); }
inline mce::Color kFestivalWarnColor() { return uncrafting::ui::c(1.f, 0.76f, 0.26f, 1.f); }

// 春节及除夕使用红金背景。每项为（除夕，正月初一）的阳历月日，按北京时间判断。
struct SpringFestivalRange {
    int year;
    int eveMonth;
    int eveDay;
    int firstMonth;
    int firstDay;
};

constexpr SpringFestivalRange kSpringFestivalRanges[] = {
    {2027, 2, 5, 2, 6},
    {2028, 1, 25, 1, 26},
    {2029, 2, 12, 2, 13},
    {2030, 2, 2, 2, 3},
    {2031, 1, 22, 1, 23},
    {2032, 2, 10, 2, 11},
    {2033, 1, 30, 1, 31},
    {2034, 2, 18, 2, 19},
    {2035, 2, 7, 2, 8},
    {2036, 1, 27, 1, 28},
};

bool isSpringFestival(std::time_t now) {
    // gmtime 按 UTC 解释，把北京时间（UTC+8）的本地日期还原出来，不受运行设备时区影响。
    std::time_t const shifted = now + 8 * 60 * 60;
    std::tm           tmValue{};
#if defined(_MSC_VER)
    if (gmtime_s(&tmValue, &shifted) != 0) return false;
#else
    std::tm const* converted = std::gmtime(&shifted);
    if (converted == nullptr) return false;
    tmValue = *converted;
#endif
    int const year  = tmValue.tm_year + 1900;
    int const month = tmValue.tm_mon + 1;
    int const day   = tmValue.tm_mday;
    for (auto const& range : kSpringFestivalRanges) {
        if (range.year != year) continue;
        bool const isEve = month == range.eveMonth && day == range.eveDay;
        bool const isNewYear = month == range.firstMonth && day == range.firstDay;
        return isEve || isNewYear;
    }
    return false;
}

// 4 月 4 日彩蛋按钮：打开两个网页（和参考项目 Sophisticated Backpacks 的彩蛋一致）。
void openCakeLinks() {
    ShellExecuteW(nullptr, L"open", L"https://www.loongly.me/html/clock.html", nullptr, nullptr, SW_SHOWNORMAL);
    ShellExecuteW(nullptr, L"open", L"https://www.loongly.me/html/lain.html", nullptr, nullptr, SW_SHOWNORMAL);
}

// ---- 客户端状态（客户端线程）----
struct State {
    bool                       ready        = false;
    bool                       incompatible = false;
    int                        helloSent    = 0;
    int                        helloTimer   = 0;
    std::optional<screen::Model> model;
    int                        page = 0;

    // 鼠标光标（GUI 坐标）与右键拖拽状态。
    float mouseX = 0.f;
    float mouseY = 0.f;
    bool  rightDragging = false;
    int   lastDragKey   = -1; // 拖拽时上次放下的槽 key（-1 = 无）
    bool  shiftDown     = false; // 由 KeyInputEvent 维护，替代 GetAsyncKeyState 轮询

    // 布局矩形（render 时填充，鼠标命中用）。
    Rect inputRect;
    Rect prevRect;
    Rect nextRect;
    Rect outputRects[kOutputSlots];
    Rect invRects[kPlayerInventorySlots];

    // 4 月 4 日彩蛋按钮（仅当天可见，render 时填充）。
    Rect cakeRect;
};

State gState;

constexpr int kHelloEveryTicks = 40; // 2 s
constexpr int kHelloAttempts   = 15;

ClientInstance* currentClient() { return ll::service::getClientInstance().as_ptr(); }

LocalPlayer* currentPlayer() {
    auto* c = currentClient();
    return c ? c->getLocalPlayer() : nullptr;
}

/// 服务端 -> 客户端数据包是否真的到达了客户端（而不是本进程的集成服务端）。
bool fromServer(NetEventCallback& callback) {
    auto handler = ll::service::getServerNetworkHandler();
    return !handler || static_cast<NetEventCallback*>(handler.as_ptr()) != &callback;
}

void sendAction(nlohmann::json body) {
    if (!gState.ready || !gState.model) return;
    body["session"] = gState.model->session;
    net::ScreenActionPacket{std::move(body)}.sendToServer();
}

void sendHello() {
    net::HelloPacket hello{nlohmann::json{{"version", "1.1.0"}, {"features", nlohmann::json::array()}}};
    hello.sendToServer();
    ++gState.helloSent;
    if (gState.helloSent == 1) debugLog("uncrafting: hello sent to the server");
}

void reset() {
    gState = {};
}

void requestClose() {
    if (!gState.model) return;
    sendAction(nlohmann::json{{"action", "close"}});
    gState.model.reset();
    gState.page = 0;
    gState.rightDragging = false;
    gState.lastDragKey   = -1;
}

// ---- 渲染 ----

void render(MinecraftUIRenderContext& ctx) {
    bool const open = gState.model.has_value();

    // 打开/关闭切换：管理鼠标抓取 + 玩家输入锁。
    static bool sLastOpen = false;
    if (open != sLastOpen) {
        sLastOpen = open;
        if (open) {
            if (auto cl = currentClient()) {
                if (cl->getMouseGrabbed()) cl->releaseMouse();
            }
            setPlayerInputLock(true);
        } else {
            if (auto cl = currentClient()) {
                if (cl->isInWorldAndNotShowingAnyMenuScreens() && !cl->getMouseGrabbed()) {
                    cl->grabMouse();
                }
            }
            setPlayerInputLock(false);
        }
    } else if (open) {
        if (auto cl = currentClient()) {
            if (cl->getMouseGrabbed()) cl->releaseMouse();
        }
    }

    if (!open) return;

    // 系统 UI 打开时自动关闭拆解台。
    if (auto cl = currentClient()) {
        if (!cl->isInWorldAndNotShowingAnyMenuScreens()) {
            requestClose();
            return;
        }
    }

    screen::Model const& m = *gState.model;
    std::time_t const now = std::time(nullptr);
    bool const        springFestival = isSpringFestival(now);

    auto gui = ctx.mClient.getGuiData();
    auto sz  = gui->mScreenSizeData->clientUIScreenSize;
    float sw = sz->x;
    float sh = sz->y;

    float const s  = std::clamp(std::min(sw / 260.f, sh / 240.f), 0.5f, 2.5f);
    float const bw = 175.f * s;
    float const bh = 164.f * s;
    float const bx = (sw - bw) / 2.f;
    float const by = (sh - bh) / 2.f;

    ctx.fillRectangle(RectangleArea{0.f, sw, 0.f, sh}, uncrafting::ui::c(0.f, 0.f, 0.f, 0.5f), 0.5f);
    ctx.flushImages(uncrafting::ui::c(1.f, 1.f, 1.f, 1.f), 1.f, HashedString{"ui_fillColor"});

    uncrafting::ui::drawTexture(
        ctx,
        springFestival ? "textures/ui/uncrafting_table_spring_festival" : "textures/ui/uncrafting_table",
        {bx, by, bw, bh}
    );

    gState.inputRect = {bx + 31.f * s, by + 30.f * s, 24.f * s, 24.f * s};
    for (int i = 0; i < kOutputSlots; ++i) {
        int col = i % 3;
        int row = i / 3;
        gState.outputRects[i] = {bx + (104.f + static_cast<float>(col) * 18.f) * s,
                                 by + (16.f + static_cast<float>(row) * 18.f) * s,
                                 16.f * s,
                                 16.f * s};
    }
    {
        // 玩家背包 36 格：slot 0~8 是快捷栏（最底下一行），slot 9~35 是主背包（上面三行）。
        static constexpr float kMainY[3]  = {83.f, 101.f, 119.f};
        static constexpr float kHotbarY   = 141.f;
        for (int slot = 0; slot < kPlayerInventorySlots; ++slot) {
            int   col;
            float y;
            if (slot < 9) {
                col = slot;
                y   = kHotbarY;
            } else {
                int const idx = slot - 9;
                col = idx % 9;
                y   = kMainY[idx / 9];
            }
            gState.invRects[slot] = {bx + (8.f + static_cast<float>(col) * 18.f) * s,
                                     by + y * s,
                                     16.f * s,
                                     16.f * s};
        }
    }

    mce::Color const titleColor = springFestival ? kFestivalTitleColor() : kTextColor();
    uncrafting::ui::drawText(ctx, tr("uncrafting.ui.title"), bx + 8.f * s, by + 4.f * s, 0.9f * s, titleColor);

    gState.prevRect = {bx + 104.f * s, by + 70.f * s, 15.f * s, 15.f * s};
    gState.nextRect = {bx + 140.f * s, by + 70.f * s, 15.f * s, 15.f * s};
    if (m.recipes.size() > 1) {
        uncrafting::ui::drawText(ctx, "<", gState.prevRect.x + 4.f * s, gState.prevRect.y + 2.f * s, 0.9f * s, titleColor);
        uncrafting::ui::drawText(ctx, ">", gState.nextRect.x + 4.f * s, gState.nextRect.y + 2.f * s, 0.9f * s, titleColor);
    }

    std::string status;
    mce::Color  statusColor = springFestival ? kFestivalTextColor() : kTextColor();
    if (m.inputType.empty()) {
        status = tr("uncrafting.ui.empty_hint");
    } else if (m.inputDurabilityBlocked) {
        status      = tr("uncrafting.ui.durability_not_full");
        statusColor = springFestival ? kFestivalWarnColor() : uncrafting::ui::c(0.82f, 0.12f, 0.12f, 1.f);
    } else if (m.recipes.empty()) {
        status = tr("uncrafting.ui.no_recipe");
    } else {
        if (gState.page < 0 || gState.page >= static_cast<int>(m.recipes.size())) gState.page = 0;
        auto const& rec = m.recipes[static_cast<std::size_t>(gState.page)];
        int times = m.inputCount / rec.resultCount;
        if (times <= 0) {
            status = trf("uncrafting.ui.need_more", gState.page + 1, static_cast<int>(m.recipes.size()), rec.resultCount, m.inputCount);
        } else {
            status = trf("uncrafting.ui.can_uncraft", gState.page + 1, static_cast<int>(m.recipes.size()), times, 0);
        }
    }
    uncrafting::ui::drawText(ctx, status, bx + 8.f * s, by + 71.f * s, 0.6f * s, statusColor);

    // ---- 4 月 4 日彩蛋按钮（UI 右下角）：蛋糕 item 图标 + 数字（年份 - 2004） ----
    {
        bool cakeVisible = false;
        int  cakeAge     = 0;
        std::tm           tm{};
        if (localtime_s(&tm, &now) == 0 && tm.tm_mon == 3 && tm.tm_mday == 4) {
            cakeVisible = true;
            cakeAge     = (tm.tm_year + 1900) - 2004;
        }
        gState.cakeRect = {};
        if (cakeVisible) {
            std::string const cakeText = "：" + std::to_string(cakeAge);
            float const textScale = 0.8f * s;
            float const textW     = uncrafting::ui::measureText(ctx, cakeText, textScale);
            float const iconSize  = 16.f * s;
            float const pad       = 3.f * s;
            float const w         = pad * 2.f + iconSize + textW;
            float const h         = 16.f * s;
            float const x         = bx + bw + 4.f * s; // 面板右下角外侧
            float const y         = by + bh - h;

            gState.cakeRect = {x, y, w, h};

            // 按钮底色 + 内层浅色
            ctx.fillRectangle(RectangleArea{x, x + w, y, y + h}, uncrafting::ui::c(0.35f, 0.35f, 0.35f, 1.f), 1.f);
            ctx.fillRectangle(RectangleArea{x + 1.f * s, x + w - 1.f * s, y + 1.f * s, y + h - 1.f * s}, uncrafting::ui::c(0.62f, 0.62f, 0.62f, 1.f), 1.f);
            ctx.flushImages(uncrafting::ui::c(1.f, 1.f, 1.f, 1.f), 1.f, HashedString{"ui_fillColor"});

            uncrafting::ui::queueItem("minecraft:cake", x + pad, y + (h - iconSize) / 2.f, s);
            uncrafting::ui::drawText(ctx, cakeText, x + pad + iconSize, y + (h - 9.f * textScale) / 2.f, textScale, kCountColor());
        }
    }

    if (!m.inputType.empty()) {
        uncrafting::ui::queueItem(m.inputType, gState.inputRect.x, gState.inputRect.y, 1.5f * s, m.inputDamage);
    }
    if (gState.page >= 0 && gState.page < static_cast<int>(m.recipes.size())) {
        auto const& rec = m.recipes[static_cast<std::size_t>(gState.page)];
        for (int i = 0; i < kOutputSlots; ++i) {
            auto const& ing = rec.grid[static_cast<std::size_t>(i)];
            if (ing.type.empty()) continue;
            uncrafting::ui::queueItem(ing.type, gState.outputRects[i].x, gState.outputRects[i].y, s);
        }
    }
    for (int slot = 0; slot < kPlayerInventorySlots; ++slot) {
        auto const& st = m.inventory[static_cast<std::size_t>(slot)];
        if (st.type.empty()) continue;
        uncrafting::ui::queueItem(st.type, gState.invRects[slot].x, gState.invRects[slot].y, s, st.damage);
    }
    // 鼠标手上的物品。
    if (!m.cursor.empty()) {
        uncrafting::ui::queueItem(m.cursor.type, gState.mouseX - 8.f * s, gState.mouseY - 8.f * s, s, m.cursor.damage);
    }
    uncrafting::ui::flushItems(ctx);

    auto drawCount = [&](std::string const& n, Rect const& r) {
        float const sc = 0.8f * s;
        float const tw = uncrafting::ui::measureText(ctx, n, sc);
        uncrafting::ui::drawText(ctx, n, r.right() - tw - 2.f * s, r.bottom() - 9.f * s, sc, kCountColor());
    };
    if (!m.inputType.empty() && m.inputCount > 1) {
        drawCount(std::to_string(m.inputCount), gState.inputRect);
    }
    if (gState.page >= 0 && gState.page < static_cast<int>(m.recipes.size())) {
        auto const& rec = m.recipes[static_cast<std::size_t>(gState.page)];
        for (int i = 0; i < kOutputSlots; ++i) {
            auto const& ing = rec.grid[static_cast<std::size_t>(i)];
            if (ing.type.empty() || ing.count <= 1) continue;
            drawCount(std::to_string(ing.count), gState.outputRects[i]);
        }
    }
    for (int slot = 0; slot < kPlayerInventorySlots; ++slot) {
        auto const& st = m.inventory[static_cast<std::size_t>(slot)];
        if (st.count <= 1) continue;
        drawCount(std::to_string(st.count), gState.invRects[slot]);
    }
    if (!m.cursor.empty() && m.cursor.count > 1) {
        float const sc = 0.8f * s;
        float const tw = uncrafting::ui::measureText(ctx, std::to_string(m.cursor.count), sc);
        uncrafting::ui::drawText(
            ctx,
            std::to_string(m.cursor.count),
            gState.mouseX - 8.f * s + 16.f * s - tw,
            gState.mouseY - 8.f * s + 16.f * s - 9.f * s,
            sc,
            kCountColor()
        );
    }

    ctx.flushText(0.f, std::nullopt);
}

// ---- 命中 / 点击 ----

/// 可放物品的目标 key：0..35 = 背包槽；100 = 输入槽；-1 = 无（按钮/输出格/空白）。
int hoverKey(float x, float y) {
    if (gState.inputRect.contains(x, y)) return 100;
    for (int slot = 0; slot < kPlayerInventorySlots; ++slot) {
        if (gState.invRects[slot].contains(x, y)) return slot;
    }
    return -1;
}

/// 发送一次“点击”动作（左键/右键）。
void sendClick(int key, bool right) {
    nlohmann::json body{{"action", "click"}, {"button", right ? "right" : "left"}};
    if (key == 100) {
        body["area"] = "input";
    } else if (key >= 0 && key < kPlayerInventorySlots) {
        body["area"]  = "inv";
        body["index"] = key;
    } else {
        return;
    }
    sendAction(std::move(body));
}

void onMouseDown(float x, float y, bool shift) {
    (void)shift;
    if (!gState.model) return;
    screen::Model const& m = *gState.model;

    // 4 月 4 日彩蛋按钮。
    if (gState.cakeRect.contains(x, y)) {
        openCakeLinks();
        return;
    }

    // 翻页按钮。
    if (m.recipes.size() > 1) {
        if (gState.prevRect.contains(x, y)) {
            gState.page = (gState.page - 1 + static_cast<int>(m.recipes.size())) % static_cast<int>(m.recipes.size());
            return;
        }
        if (gState.nextRect.contains(x, y)) {
            gState.page = (gState.page + 1) % static_cast<int>(m.recipes.size());
            return;
        }
    }

    // 输出格：左键拆解一次。
    for (int i = 0; i < kOutputSlots; ++i) {
        if (!gState.outputRects[i].contains(x, y)) continue;
        if (gState.page >= 0 && gState.page < static_cast<int>(m.recipes.size())) {
            auto const& rec = m.recipes[static_cast<std::size_t>(gState.page)];
            if (!rec.grid[static_cast<std::size_t>(i)].type.empty()) {
                sendAction(nlohmann::json{{"action", "take_output"}, {"recipe", rec.id}});
            }
        }
        return;
    }

    // 输入槽 / 背包槽：左键拿起 / 放下。
    int const key = hoverKey(x, y);
    if (key >= 0) {
        sendClick(key, false);
        return;
    }

    // 点击 UI 外：丢弃手上的物品（全部）。
    if (!m.cursor.empty()) {
        sendAction(nlohmann::json{{"action", "drop"}, {"count", m.cursor.count}});
    }
}

void onMouseUp(float x, float y) {
    (void)x;
    (void)y;
}

// ---- 数据包处理器（客户端线程）----

class WelcomeHandler : public ll::network::PacketHandlerBase<WelcomeHandler, net::WelcomePacket> {
public:
    void handlePacket(NetworkIdentifier const&, NetEventCallback& cb, ll::network::PacketSide, net::WelcomePacket const& p) const {
        if (!fromServer(cb)) return;
        if (!p.valid() || p.body.value("incompatible", false)) {
            if (!gState.incompatible) {
                log().warn("uncrafting: server mod is incompatible (protocol {}); closing the native UI", p.version);
            }
            gState.incompatible = true;
            gState.ready        = false;
            return;
        }
        if (!gState.ready) debugLog("uncrafting: server ready (server mod {})", p.body.value("version", std::string{}));
        gState.ready = true;
    }
};

class ScreenOpenHandler : public ll::network::PacketHandlerBase<ScreenOpenHandler, net::ScreenOpenPacket> {
public:
    void handlePacket(NetworkIdentifier const&, NetEventCallback& cb, ll::network::PacketSide, net::ScreenOpenPacket const& p) const {
        if (!fromServer(cb) || !p.valid()) return;
        gState.model = screen::Model::fromJson(p.body);
        gState.page  = 0;
        gState.rightDragging = false;
        gState.lastDragKey   = -1;
    }
};

class ScreenUpdateHandler : public ll::network::PacketHandlerBase<ScreenUpdateHandler, net::ScreenUpdatePacket> {
public:
    void handlePacket(NetworkIdentifier const&, NetEventCallback& cb, ll::network::PacketSide, net::ScreenUpdatePacket const& p) const {
        if (!fromServer(cb) || !p.valid() || !gState.model) return;
        auto m = screen::Model::fromJson(p.body);
        if (m.session != gState.model->session) return;
        gState.model = std::move(m);
    }
};

class ScreenCloseHandler : public ll::network::PacketHandlerBase<ScreenCloseHandler, net::ScreenClosePacket> {
public:
    void handlePacket(NetworkIdentifier const&, NetEventCallback& cb, ll::network::PacketSide, net::ScreenClosePacket const& p) const {
        if (!fromServer(cb) || !p.valid()) return;
        if (gState.model && p.body.value("session", 0u) == gState.model->session) {
            gState.model.reset();
            gState.page = 0;
        }
    }
};

// ---- 鼠标 Hook：界面打开时保持 OS 鼠标自由 ----

LL_TYPE_INSTANCE_HOOK(
    GrabMouseHook,
    ll::memory::HookPriority::Normal,
    ClientInstance,
    &ClientInstance::$grabMouse,
    void
) {
    if (gState.model) return;
    origin();
}

std::vector<ll::event::ListenerPtr> gListeners;

} // namespace

void install() {
    auto& bus = ll::event::EventBus::getInstance();

    GrabMouseHook::hook();

    // 每客户端 tick：尝试握手。
    gListeners.push_back(bus.emplaceListener<ll::event::world::ClientLevelTickEvent>([](auto&) {
        if (gState.ready || gState.incompatible || gState.helloSent >= kHelloAttempts) return;
        if (!currentPlayer()) return;
        if (--gState.helloTimer > 0) return;
        gState.helloTimer = kHelloEveryTicks;
        sendHello();
    }));

    gListeners.push_back(bus.emplaceListener<ll::event::client::ClientExitLevelEvent>([](auto&) { reset(); }));

    gListeners.push_back(bus.emplaceListener<ll::event::input::KeyInputEvent>([](ll::event::input::KeyInputEvent& event) {
        int  key  = static_cast<int>(event.keyCode());
        bool down = event.isDown();
        // 无论拆解台是否打开都跟踪 Shift 的按下/松开（左右 Shift 都算）。
        // 0x10 = VK_SHIFT, 0xA0 = VK_LSHIFT, 0xA1 = VK_RSHIFT；使用裸数字避免依赖 Windows 的 VK_ 宏。
        if (key == 0x10 || key == 0xA0 || key == 0xA1) {
            gState.shiftDown = down;
        }
        if (!gState.model) return;
        if (!down) return;
        if (key == 0x1B) { // ESC：关闭（不打开游戏菜单）
            event.cancel();
            requestClose();
            return;
        }
        if (key == 87 || key == 65 || key == 83 || key == 68 || key == 32 || key == 0xA0 || key == 0xA1) {
            event.cancel();
        }
    }));

    gListeners.push_back(bus.emplaceListener<ll::event::AfterUIRenderEvent>([](ll::event::AfterUIRenderEvent& ev) {
        render(ev.uiRenderContext());
    }));

    gListeners.push_back(bus.emplaceListener<ll::event::input::MouseInputEvent>([](ll::event::input::MouseInputEvent& ev) {
        if (!gState.model) return;
        int const action = static_cast<int>(ev.actionButtonId());

        auto client = currentClient();
        float scale = client ? client->getGuiData()->mInvGuiScale : 1.f;
        float x     = static_cast<float>(ev.x()) * scale;
        float y     = static_cast<float>(ev.y()) * scale;

        if (action == MouseAction::ActionMove) {
            gState.mouseX = x;
            gState.mouseY = y;
            // 右键拖拽：经过新槽位时各放一个。
            if (gState.rightDragging) {
                int const key = hoverKey(x, y);
                if (key >= 0 && key != gState.lastDragKey) {
                    gState.lastDragKey = key;
                    sendClick(key, true);
                }
            }
            return;
        }

        if (action == MouseAction::ActionLeft) {
            if (ev.buttonData() == MouseAction::DataDown) {
                ev.cancel();
                onMouseDown(x, y, gState.shiftDown);
            } else {
                // 左键释放：不 cancel，让游戏正常处理释放，避免卡键。
                onMouseUp(x, y);
            }
        } else if (action == MouseAction::ActionRight) {
            if (ev.buttonData() == MouseAction::DataDown) {
                ev.cancel();
                gState.rightDragging = true;
                int const key        = hoverKey(x, y);
                gState.lastDragKey   = key;
                if (key >= 0) {
                    sendClick(key, true);
                } else {
                    // 右键点在空白处：丢弃一个。
                    sendAction(nlohmann::json{{"action", "drop"}, {"count", 1}});
                }
            } else {
                // 右键释放：不 cancel，让游戏正常处理释放；否则输入状态会卡在「按住」，
                // 反复触发 PlayerInteractBlockEvent，导致 UI 关闭后又立刻被打开。
                gState.rightDragging = false;
                gState.lastDragKey   = -1;
            }
        }
    }));
}

void uninstall() {
    auto& bus = ll::event::EventBus::getInstance();
    for (auto& l : gListeners) bus.removeListener(l);
    gListeners.clear();
    GrabMouseHook::unhook();
    reset();
}

} // namespace uncrafting::client

#endif // UT_CLIENT

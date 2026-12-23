#include "mod/UncraftingTable.h"

#include "uncrafting/Common.h"
#include "uncrafting/Screen.h"

#include "ll/api/event/EventBus.h"
#include "ll/api/event/input/KeyInputEvent.h"
#include "ll/api/event/input/MouseInputEvent.h"
#include "ll/api/event/player/PlayerDisconnectEvent.h"
#include "ll/api/event/player/PlayerInteractBlockEvent.h"
#include "ll/api/event/render/UIRenderEvent.h"
#include "ll/api/event/world/ServerLevelTickEvent.h"
#include "ll/api/i18n/I18n.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/mod/RegisterHelper.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/service/TargetedBedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/gui/GuiData.h"
#include "mc/deps/input/MouseAction.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/dimension/Dimension.h"

#include <windows.h>

#pragma comment(lib, "user32")

namespace uncrafting {

// 拆解台界面打开期间：拦截 ClientInstance::grabMouse()，让鼠标保持「释放」状态（OS 鼠标自由）。
LL_TYPE_INSTANCE_HOOK(
    GrabMouseHook,
    ll::memory::HookPriority::Normal,
    ClientInstance,
    &ClientInstance::$grabMouse,
    void
) {
    if (screen::isOpen()) {
        return;
    }
    origin();
}

UncraftingTable& UncraftingTable::getInstance() {
    static UncraftingTable instance;
    return instance;
}

bool UncraftingTable::load() {
    if (auto result = ll::i18n::getInstance().load(getSelf().getLangDir()); !result) {
        getSelf().getLogger().error("i18n load failed");
        result.error().log(getSelf().getLogger());
    }
    getSelf().getLogger().info("UncraftingTable (LeviLamina) loading...");
    return true;
}

bool UncraftingTable::enable() {
    auto& bus = ll::event::EventBus::getInstance();

    GrabMouseHook::hook();

    // ---------------- every tick (server thread): execute queued UI actions ----------------
    bus.emplaceListener<ll::event::world::ServerLevelTickEvent>([](ll::event::world::ServerLevelTickEvent&) {
        screen::tick();
    });

    // ---------------- key input (client) ----------------
    bus.emplaceListener<ll::event::input::KeyInputEvent>([](ll::event::input::KeyInputEvent& event) {
        if (!screen::isOpen()) {
            return;
        }
        int  key  = static_cast<int>(event.keyCode());
        bool down = event.isDown();
        if (!down) {
            return;
        }
        if (key == 0x1B) { // ESC：关闭拆解台界面（不打开游戏菜单）
            event.cancel();
            screen::requestClose();
            return;
        }
        // 屏蔽移动：WASD / 空格 / 冲刺 / 潜行。
        if (key == 87 || key == 65 || key == 83 || key == 68 || key == 32 || key == 0xA0 || key == 0xA1) {
            event.cancel();
        }
    });

    // ---------------- C++ UI render (client) ----------------
    bus.emplaceListener<ll::event::AfterUIRenderEvent>([](ll::event::AfterUIRenderEvent& ev) {
        // 系统 UI（容器/背包/菜单等）打开时，自动关闭拆解台 UI。
        if (screen::isOpen()) {
            if (auto client = ll::service::getClientInstance()) {
                if (!client->isInWorldAndNotShowingAnyMenuScreens()) {
                    screen::requestClose();
                    return;
                }
            }
        }
        screen::render(ev.uiRenderContext());
    });

    // ---------------- mouse input (client) ----------------
    bus.emplaceListener<ll::event::input::MouseInputEvent>([](ll::event::input::MouseInputEvent& ev) {
        int action = static_cast<int>(ev.actionButtonId());
        if (action == MouseAction::ActionMove) {
            if (auto client = ll::service::getClientInstance()) {
                float scale = client->getGuiData()->mInvGuiScale;
                screen::setMousePos(static_cast<float>(ev.x()) * scale, static_cast<float>(ev.y()) * scale);
            }
            return;
        }
        if (action != MouseAction::ActionLeft) {
            return;
        }
        if (!screen::isOpen()) {
            return;
        }
        auto client = ll::service::getClientInstance();
        if (!client) {
            return;
        }
        float scale = client->getGuiData()->mInvGuiScale;
        float x     = static_cast<float>(ev.x()) * scale;
        float y     = static_cast<float>(ev.y()) * scale;
        ev.cancel();
        if (ev.buttonData() == MouseAction::DataDown) {
            bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            screen::onMouseDown(x, y, shift);
        } else {
            screen::onMouseUp(x, y);
        }
    });

    // ---------------- disconnect: close the UI ----------------
    bus.emplaceListener<ll::event::player::PlayerDisconnectEvent>([](ll::event::player::PlayerDisconnectEvent& event) {
        screen::closeFor(event.self());
    });

    // ---------------- interact block (right-click block) ----------------
    bus.emplaceListener<ll::event::player::PlayerInteractBlockEvent>(
        [](ll::event::player::PlayerInteractBlockEvent& event) {
            Player& player = event.self();
            auto&   src    = player.getDimension().getBlockSourceFromMainChunkSource();
            auto const& blk = src.getBlock(event.blockPos());
            if (blk.getTypeName() != kTableBlock) {
                return;
            }
            // 潜行右键：不打开拆解台 UI（不拦截事件，交给原版正常处理，例如手持方块时放置）。
            if (player.isSneaking()) {
                return;
            }
            // UI 已经开着：不重复 open（open() 会清空输入槽，重入会丢物品）。
            if (screen::isOpen()) 
            {
                event.cancel();
                return;                
            }
            event.cancel();
            screen::open(player);
        }
    );

    getSelf().getLogger().info("UncraftingTable enabled.");
    return true;
}

bool UncraftingTable::disable() {
    GrabMouseHook::unhook();
    screen::closeAll();
    getSelf().getLogger().info("UncraftingTable disabled.");
    return true;
}

} // namespace uncrafting

LL_REGISTER_MOD(uncrafting::UncraftingTable, uncrafting::UncraftingTable::getInstance());

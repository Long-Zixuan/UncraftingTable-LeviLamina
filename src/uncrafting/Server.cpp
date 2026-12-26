#include "uncrafting/Server.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/player/PlayerDisconnectEvent.h"
#include "ll/api/event/player/PlayerInteractBlockEvent.h"
#include "ll/api/event/world/ServerLevelTickEvent.h"
#include "ll/api/mod/NativeMod.h"
#include "ll/api/service/Bedrock.h"

#include "mc/common/SubClientId.h"
#include "mc/network/NetEventCallback.h"
#include "mc/network/NetworkIdentifier.h"
#include "mc/network/ServerNetworkHandler.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/Dimension.h"

#include "uncrafting/Common.h"
#include "uncrafting/DebugLog.h"
#include "uncrafting/Packets.h"
#include "uncrafting/RecipeLookup.h"
#include "uncrafting/ScreenModel.h"

namespace uncrafting::server {

namespace {

ll::io::Logger& log() {
    static auto* logger = [] {
        auto mod = ll::mod::NativeMod::current();
        return mod ? &mod->getLogger() : nullptr;
    }();
    return *logger;
}

std::string modVersion() {
    auto mod = ll::mod::NativeMod::current();
    if (!mod) return "0.0.0";
    auto const& v = mod->getManifest().version;
    return v ? v->to_string() : "0.0.0";
}

std::int64_t keyOf(Player const& p) { return p.getOrCreateUniqueID().rawID; }

Player* findPlayer(std::int64_t key) {
    auto level = ll::service::getLevel();
    if (!level) return nullptr;
    ActorUniqueID id;
    id.rawID = key;
    return level->getPlayer(id);
}

// ---- companion 握手状态（服务端线程）----
std::unordered_map<std::int64_t, bool> gCompanions;

bool hasCompanion(Player const& p) { return gCompanions.contains(keyOf(p)); }

void setCompanion(Player const& p, bool on) {
    if (on) gCompanions[keyOf(p)] = true;
    else gCompanions.erase(keyOf(p));
}

// ---- 右键交互去抖：按住右键会反复触发 PlayerInteractBlockEvent ----
std::int64_t gTick = 0; ///< 服务端 tick 计数
std::unordered_map<std::int64_t, std::int64_t> gInteractCooldown; ///< player key -> 上次处理 tick
constexpr std::int64_t kInteractCooldownTicks = 10;              ///< 去抖窗口（~0.5 s）

/// 数据包真正到达本进程服务端时才返回对应玩家；否则返回 nullptr（客户端必须忽略）。
Player* senderOf(NetworkIdentifier const& source, NetEventCallback& callback, SubClientId subId) {
    auto handler = ll::service::getServerNetworkHandler();
    if (!handler) return nullptr;
    if (static_cast<NetEventCallback*>(handler.as_ptr()) != &callback) return nullptr;
    return handler->$_getServerPlayer(source, subId);
}

/// 只把 companion 数据包发给宣告过客户端的玩家。
template <class P>
void send(Player& player, P const& packet) {
    if (!hasCompanion(player)) return;
    packet.sendTo(player);
}

/// 用展示数据重建 ItemStack；耐久损耗值一并还原，避免拿起/放下时把损坏物品“修好”。
ItemStack makeStack(std::string const& type, int count, int damage) {
    ItemStack stack;
    stack.reinit(type, count, 0);
    if (damage > 0) stack.setDamageValue(static_cast<short>(damage));
    return stack;
}

screen::Slot slotOf(ItemStack const& st) {
    if (st.isNull()) return {};
    return screen::Slot{st.getTypeName(), static_cast<int>(st.mCount), static_cast<int>(st.getDamageValue())};
}

/// 有耐久度且不是满耐久（武器、盔甲、工具等）→ 禁止拆解。
bool isDurabilityBlocked(std::string const& type, int count, int damage) {
    if (type.empty() || count <= 0 || damage <= 0) return false;
    ItemStack stack = makeStack(type, count, damage);
    return stack.isDamageableItem() && stack.isDamaged();
}

// ---- 每个玩家的拆解台会话（服务端权威）----

struct Session {
    std::int64_t     key = 0;
    std::uint32_t    sessionId = 0;
    std::string      inputType;
    int              inputCount = 0;
    int              inputDamage = 0;
    std::vector<UncraftRecipe> recipes;
    std::array<screen::Slot, kPlayerInventorySlots> inventory;
    screen::Slot cursor; ///< 鼠标手上拿着的物品（服务端权威）
    std::string      lastJson; ///< 上次下发的模型 JSON，用于去重
};

std::unordered_map<std::int64_t, Session> gSessions;
std::uint32_t                             gNextSessionId = 1;

void rebuildSnapshot(Session& s, Player& p) {
    auto& inv = p.getInventory();
    for (int i = 0; i < kPlayerInventorySlots; ++i) {
        s.inventory[static_cast<std::size_t>(i)] = slotOf(inv.getItem(i));
    }
}

void recomputeRecipes(Session& s) {
    if (s.inputType.empty()) {
        s.recipes.clear();
        return;
    }
    s.recipes = findUncraftRecipes(s.inputType);
}

screen::Model buildModel(Session const& s) {
    screen::Model m;
    m.session    = s.sessionId;
    m.inputType  = s.inputType;
    m.inputCount = s.inputCount;
    m.inputDamage = s.inputDamage;
    m.inputDurabilityBlocked = isDurabilityBlocked(s.inputType, s.inputCount, s.inputDamage);
    m.inventory  = s.inventory;
    m.cursor     = s.cursor;
    for (auto const& rec : s.recipes) {
        screen::RecipeView r;
        r.id          = rec.recipeId;
        r.resultCount = rec.resultCount;
        for (int i = 0; i < 9; ++i) {
            r.grid[static_cast<std::size_t>(i)] = screen::Slot{rec.grid[static_cast<std::size_t>(i)].typeName,
                                                               rec.grid[static_cast<std::size_t>(i)].count};
        }
        m.recipes.push_back(std::move(r));
    }
    return m;
}

void pushUpdate(Session& s, Player& p, bool open) {
    auto  model = buildModel(s);
    auto  json  = model.toJson();
    auto  dump  = json.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    if (dump == s.lastJson) return;
    s.lastJson = dump;
    if (open) send(p, net::ScreenOpenPacket{std::move(json)});
    else send(p, net::ScreenUpdatePacket{std::move(json)});
}

void addStack(Player& p, screen::Slot const& slot) {
    if (slot.empty()) return;
    ItemStack stack = makeStack(slot.type, slot.count, slot.damage);
    auto& inv = p.getInventory();
    if (!inv.add(stack)) p.drop(stack, false);
}

void addStack(Player& p, std::string const& typeName, int count) {
    addStack(p, screen::Slot{typeName, count, 0});
}

void returnInputToInventory(Session& s, Player& p) {
    if (s.inputType.empty() || s.inputCount <= 0) return;
    addStack(p, screen::Slot{s.inputType, s.inputCount, s.inputDamage});
    s.inputType.clear();
    s.inputCount = 0;
    s.inputDamage = 0;
}

// ---- 鼠标点击：cursor 与单个槽之间做一次左键/右键交换（原版容器规则）----

/// 物品类型对应的最大堆叠数（拿不到就 64）。
int maxStack(std::string const& type) {
    ItemStack s;
    s.reinit(type, 1, 0);
    int m = s.isNull() ? 64 : static_cast<int>(s.getMaxStackSize());
    return m > 0 ? m : 64;
}

/// 通用点击：cur 是手上的物品，get/set 读写目标槽（type/count）。
template <class Get, class Set>
void clickSlot(screen::Slot& cur, Get get, Set set, bool right) {
    screen::Slot slot = get();
    if (cur.empty() && slot.empty()) return;

    if (!right) {
        // 左键：整叠拿起 / 整叠放下 / 合并 / 交换
        if (!cur.empty() && !slot.empty() && cur.type == slot.type && cur.damage == slot.damage) {
            int const room = maxStack(slot.type) - slot.count;
            int const move = std::min(cur.count, room);
            if (move > 0) {
                slot.count += move;
                cur.count  -= move;
            }
        } else if (cur.empty()) {
            cur  = slot;
            slot = {};
        } else if (slot.empty()) {
            slot = cur;
            cur  = {};
        } else {
            std::swap(cur, slot);
        }
    } else {
        // 右键：拿起一半 / 放一个
        if (cur.empty()) {
            int const half = (slot.count + 1) / 2;
            cur            = screen::Slot{slot.type, half, slot.damage};
            slot.count    -= half;
        } else if (slot.empty()) {
            slot       = screen::Slot{cur.type, 1, cur.damage};
            cur.count -= 1;
        } else if (cur.type == slot.type && cur.damage == slot.damage && slot.count < maxStack(slot.type)) {
            slot.count += 1;
            cur.count  -= 1;
        }
        // 不同物品的槽：右键不放
    }

    if (cur.count <= 0) cur = {};
    if (slot.count <= 0) slot = {};
    set(slot);
}

/// 点击玩家背包槽。
void clickInv(Session& s, Player& p, int slot, bool right) {
    if (slot < 0 || slot >= kPlayerInventorySlots) return;
    auto& inv = p.getInventory();
    clickSlot(
        s.cursor,
        [&]() { return slotOf(inv.getItem(slot)); },
        [&](screen::Slot const& v) {
            if (v.empty()) {
                inv.setItem(slot, ItemStack{});
            } else {
                inv.setItem(slot, makeStack(v.type, v.count, v.damage));
            }
        },
        right
    );
}

/// 点击输入槽（虚拟槽）。
void clickInput(Session& s, bool right) {
    clickSlot(
        s.cursor,
        [&]() { return screen::Slot{s.inputType, s.inputCount, s.inputDamage}; },
        [&](screen::Slot const& v) {
            s.inputType  = v.type;
            s.inputCount = v.count;
            s.inputDamage = v.damage;
        },
        right
    );
}

/// 点击 UI 外：丢弃手上的物品（count 个；count<=0 表示全部）。
void dropCursor(Session& s, Player& p, int count) {
    if (s.cursor.empty()) return;
    int n = count > 0 ? std::min(count, s.cursor.count) : s.cursor.count;
    if (n <= 0) return;
    ItemStack stack = makeStack(s.cursor.type, n, s.cursor.damage);
    p.drop(stack, false);
    s.cursor.count -= n;
    if (s.cursor.count <= 0) s.cursor = {};
}

void doTakeOutput(Session& s, Player& p, std::string const& recipeId) {
    auto it = std::find_if(s.recipes.begin(), s.recipes.end(), [&](UncraftRecipe const& r) {
        return r.recipeId == recipeId;
    });
    if (it == s.recipes.end()) return;
    auto const& rec = *it;

    // 武器、盔甲、工具等有耐久度的物品，耐久未满时禁止拆解。
    if (isDurabilityBlocked(s.inputType, s.inputCount, s.inputDamage)) return;

    if (s.inputCount < rec.resultCount) return;

    s.inputCount -= rec.resultCount;
    if (s.inputCount <= 0) {
        s.inputType.clear();
        s.inputCount = 0;
        s.inputDamage = 0;
    }

    for (auto const& ing : rec.grid) {
        if (ing.typeName.empty()) continue;
        addStack(p, ing.typeName, ing.count);
    }

    p.sendInventory(false);
    recomputeRecipes(s);
}

void handleAction(Player& player, nlohmann::json const& body) {
    auto it = gSessions.find(keyOf(player));
    if (it == gSessions.end()) return;
    Session& s = it->second;

    std::string action = body.value("action", std::string{});
    bool const  right  = body.value("button", std::string{}) == "right";

    if (action == "click") {
        std::string const area = body.value("area", std::string{});
        if (area == "inv") {
            clickInv(s, player, body.value("index", -1), right);
        } else if (area == "input") {
            clickInput(s, right);
            recomputeRecipes(s);
        }
    } else if (action == "drop") {
        dropCursor(s, player, body.value("count", -1));
    } else if (action == "take_output") {
        doTakeOutput(s, player, body.value("recipe", std::string{}));
    } else if (action == "close") {
        returnInputToInventory(s, player);
        if (!s.cursor.empty()) addStack(player, s.cursor);
        s.cursor = {};
        player.sendInventory(false);
        gInteractCooldown[keyOf(player)] = gTick; // 关闭后短暂去抖，防止残留的按住右键立刻重开
        send(player, net::ScreenClosePacket{nlohmann::json{{"session", s.sessionId}}});
        gSessions.erase(it);
        return;
    } else {
        return;
    }

    player.sendInventory(false);
    rebuildSnapshot(s, player);
    pushUpdate(s, player, false);
}

// ---- 数据包处理器 ----

class HelloHandler : public ll::network::PacketHandlerBase<HelloHandler, net::HelloPacket> {
public:
    void handlePacket(
        NetworkIdentifier const&   source,
        NetEventCallback&          callback,
        ll::network::PacketSide,
        net::HelloPacket const&    packet
    ) const {
        auto* player = senderOf(source, callback, packet.mSenderSubId);
        if (!player) return;
        if (!packet.valid()) {
            net::WelcomePacket reply{nlohmann::json{{"version", modVersion()}, {"incompatible", true}}};
            reply.sendTo(*player);
            return;
        }
        bool fresh = !hasCompanion(*player);
        setCompanion(*player, true);
        if (fresh) debugLog("uncrafting: {} uses the client mod (companion on)", player->getRealName());
        net::WelcomePacket reply{nlohmann::json{{"version", modVersion()}}};
        reply.sendTo(*player);
    }
};

class ScreenActionHandler : public ll::network::PacketHandlerBase<ScreenActionHandler, net::ScreenActionPacket> {
public:
    void handlePacket(
        NetworkIdentifier const&   source,
        NetEventCallback&          callback,
        ll::network::PacketSide,
        net::ScreenActionPacket const& packet
    ) const {
        auto* player = senderOf(source, callback, packet.mSenderSubId);
        if (!player || !packet.valid() || !hasCompanion(*player)) return;
        try {
            handleAction(*player, packet.body);
        } catch (std::exception const& e) {
            log().error("uncrafting: screen action failed: {}", e.what());
        }
    }
};

// ---- 打开 / 关闭 / 每 tick ----

void open(Player& player) {
    std::int64_t key = keyOf(player);
    Session      s;
    s.key       = key;
    s.sessionId = gNextSessionId++;
    recomputeRecipes(s);
    rebuildSnapshot(s, player);
    // 清空 lastJson，确保首次一定下发。
    s.lastJson.clear();
    auto& stored = gSessions[key] = std::move(s);
    pushUpdate(stored, player, true);
}

void closeFor(Player& player) {
    gSessions.erase(keyOf(player));
}

void closeAll() {
    gSessions.clear();
}

void tick() {
    ++gTick;
    if (gSessions.empty()) return;
    std::vector<std::int64_t> gone;
    for (auto& [key, s] : gSessions) {
        auto* player = findPlayer(key);
        if (!player) {
            gone.push_back(key);
            continue;
        }
        rebuildSnapshot(s, *player);
        pushUpdate(s, *player, false);
    }
    for (auto key : gone) gSessions.erase(key);
}

// ---- 模块安装 ----

std::vector<ll::event::ListenerPtr> gListeners;

} // namespace

void install() {
    auto& bus = ll::event::EventBus::getInstance();

    gListeners.push_back(bus.emplaceListener<ll::event::player::PlayerInteractBlockEvent>(
        [](ll::event::player::PlayerInteractBlockEvent& event) {
            Player& player = event.self();
            if (!hasCompanion(player)) return; // 无客户端模组：不拦截，走原版交互
            auto& src = player.getDimension().getBlockSourceFromMainChunkSource();
            auto const& blk = src.getBlock(event.blockPos());
            if (blk.getTypeName() != kTableBlock) return;
            if (player.isSneaking()) return; // 潜行右键：交给原版（例如手持方块放置）

            std::int64_t const key = keyOf(player);
            // 按住右键会反复触发此事件：去抖，避免一次右键反复 open。
            if (auto it = gInteractCooldown.find(key); it != gInteractCooldown.end() && gTick - it->second < kInteractCooldownTicks) {
                event.cancel();
                return;
            }
            if (gSessions.contains(key)) { // 已打开：拦截右键，避免重复 open
                event.cancel();
                gInteractCooldown[key] = gTick; // 打开期间持续刷新去抖
                return;
            }
            event.cancel();
            gInteractCooldown[key] = gTick;
            open(player);
        }
    ));

    gListeners.push_back(bus.emplaceListener<ll::event::player::PlayerDisconnectEvent>(
        [](ll::event::player::PlayerDisconnectEvent& event) {
            setCompanion(event.self(), false);
            closeFor(event.self());
        }
    ));

    gListeners.push_back(bus.emplaceListener<ll::event::world::ServerLevelTickEvent>(
        [](ll::event::world::ServerLevelTickEvent&) { tick(); }
    ));
}

void uninstall() {
    auto& bus = ll::event::EventBus::getInstance();
    for (auto& l : gListeners) bus.removeListener(l);
    gListeners.clear();
    gCompanions.clear();
    closeAll();
}

} // namespace uncrafting::server

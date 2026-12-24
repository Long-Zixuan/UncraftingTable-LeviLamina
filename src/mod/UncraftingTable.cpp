#include "mod/UncraftingTable.h"

#include "uncrafting/Server.h"
#ifdef UT_CLIENT
#include "uncrafting/Client.h"
#endif

#include "ll/api/i18n/I18n.h"
#include "ll/api/mod/RegisterHelper.h"

namespace uncrafting {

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
    server::install();
#ifdef UT_CLIENT
    client::install();
#endif
    getSelf().getLogger().info("UncraftingTable enabled.");
    return true;
}

bool UncraftingTable::disable() {
#ifdef UT_CLIENT
    client::uninstall();
#endif
    server::uninstall();
    getSelf().getLogger().info("UncraftingTable disabled.");
    return true;
}

} // namespace uncrafting

LL_REGISTER_MOD(uncrafting::UncraftingTable, uncrafting::UncraftingTable::getInstance());

#pragma once

#include "uncrafting/Common.h"

#include "ll/api/io/Logger.h"
#include "ll/api/mod/NativeMod.h"

#include <utility>

namespace uncrafting {

/// 调试日志：仅在 IS_DEBUG == true 时输出（走 mod logger 的 info 级别）。
/// 调试用途的日志统一用这个函数；必要的日志（错误 / 警告 / 启动 / 存档等）仍用 getLogger() / log()。
template <typename... Args>
inline void debugLog(fmt::format_string<Args...> fmt, Args&&... args) {
#if IS_DEBUG
    if (auto mod = ll::mod::NativeMod::current()) {
        mod->getLogger().info(fmt, std::forward<Args>(args)...);
    }
#else
    (void)fmt;
    ((void)args, ...);
#endif
}

} // namespace uncrafting

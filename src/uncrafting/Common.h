#pragma once

#include <cstdint>
#include <string_view>

namespace uncrafting {

// Bedrock 命名空间标识符（behavior pack 里定义的方块 / 物品 id）。
inline constexpr std::string_view kNamespace = "uncrafting_table";

// 拆解台方块（放置后的方块）与物品（可合成、可放置的物品牌）。
inline constexpr std::string_view kTableBlock = "uncrafting_table:uncrafting_table_block";
inline constexpr std::string_view kTableItem  = "uncrafting_table:uncrafting_table";

// 输入槽数量（1 个待拆解物品槽）。
inline constexpr int kInputSlots = 1;

// 输出槽数量：合成配方最多 3x3 = 9 个原料。
// 说明：需求里的“9x9 输出槽”按“3x3 共 9 个输出槽”实现——一张工作台配方最多只有 9 格原料，
// 拆解台一次展示一张配方（多个配方用下方翻页按钮切换）。
inline constexpr int kOutputSlots = 9;

// 玩家背包槽数量（主背包 + 快捷栏）。
inline constexpr int kPlayerInventorySlots = 36;

// 客户端-服务端 companion 协议版本。任何不兼容改动（数据包或屏幕模型结构）都要 +1。
inline constexpr int kProtocolVersion = 2;

} // namespace uncrafting

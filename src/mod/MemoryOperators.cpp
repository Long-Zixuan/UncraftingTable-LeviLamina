// 让本模组 DLL 使用 LeviLamina 的统一内存分配算子（operator new/delete）。
// 缺少这个，LeviLamina 会拒绝加载模组：
//   "will not be loaded because it isn't using the unified memory allocation operator"
#define LL_MEMORY_OPERATORS
#include "ll/api/memory/MemoryOperators.h" // IWYU pragma: keep

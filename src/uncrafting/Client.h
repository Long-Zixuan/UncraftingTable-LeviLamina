#pragma once

// 客户端部分：companion 握手、从服务端模型渲染拆解台界面、把鼠标/键盘意图发给服务端。
//
// 仅客户端构建编译（#ifdef UT_CLIENT）。在本地世界，它与同一进程里的集成服务端
// （见 Server.h）通过运行时数据包通信，与多人联机走完全相同的代码路径。

namespace uncrafting::client {

/// 注册数据包处理器、事件监听与鼠标 Hook。
void install();
/// 反注册并清空客户端状态。
void uninstall();

} // namespace uncrafting::client

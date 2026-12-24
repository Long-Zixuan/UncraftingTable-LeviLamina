#pragma once

// 服务端（权威）部分：companion 握手、每个玩家的拆解台会话、动作校验与库存变更。
//
// 在专用服务器上只有这一半运行；在客户端构建里，它运行在本地世界的集成服务端里。
// 数据包动作（ScreenActionPacket）在服务端线程处理，与 ServerLevelTickEvent 同一线程，
// 因此这里的状态（gSessions/gCompanions）无需跨线程加锁。

namespace uncrafting::server {

/// 注册数据包处理器与事件监听（玩家交互、掉线、每 tick）。
void install();
/// 反注册并关闭所有会话。
void uninstall();

} // namespace uncrafting::server

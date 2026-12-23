#pragma once

class Player;
class MinecraftUIRenderContext;

namespace uncrafting::screen {

/// 打开拆解台界面。
void open(Player& player);

/// 立即关闭界面。
void close();

/// 通过动作队列请求关闭（先归还临时状态）。
void requestClose();

bool isOpen();

/// 绘制界面（在 AfterUIRenderEvent 里调用，客户端线程）。
void render(MinecraftUIRenderContext& ctx);

/// 左键按下（在 MouseInputEvent 里调用，客户端线程）。
void onMouseDown(float x, float y, bool shift);

/// 左键释放。
void onMouseUp(float x, float y);

/// 记录当前鼠标位置（GUI 单位）。
void setMousePos(float x, float y);

/// 执行排队动作（每个服务端 tick 调用一次）。
void tick();

/// 为特定玩家关闭界面（掉线时用）。
void closeFor(Player& player);

/// 为所有人关闭（模组禁用时用）。
void closeAll();

} // namespace uncrafting::screen

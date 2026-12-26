#pragma once

#include <string>

class MinecraftUIRenderContext;

namespace mce {
struct Color;
}

namespace uncrafting::ui {

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    bool  contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

mce::Color c(float r, float g, float b, float a);

void drawText(
    MinecraftUIRenderContext& ctx,
    std::string const&        s,
    float                     x,
    float                     y,
    float                     scale,
    mce::Color                color
);

/// 测量一段文字在给定缩放下的宽度（用于右对齐）。
float measureText(MinecraftUIRenderContext& ctx, std::string const& s, float scale);

/// 把一格 item 图标加入待渲染队列（之后由 flushItems 统一渲染）；damage 用于显示耐久条。
void queueItem(std::string const& typeName, float x, float y, float scale, int damage = 0);

/// 渲染并清空所有已排队的 item 图标。
void flushItems(MinecraftUIRenderContext& ctx);

/// 从资源包路径（如 "textures/ui/arrow"）绘制一张纹理；找不到时静默跳过。
void drawTexture(
    MinecraftUIRenderContext& ctx,
    std::string const&        path,
    Rect const&               r,
    Rect const&               uv = {0.f, 0.f, 1.f, 1.f}
);

} // namespace uncrafting::ui

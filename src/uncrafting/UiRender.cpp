#ifdef UT_CLIENT

#include "uncrafting/UiRender.h"

#include "mc/client/game/IClientInstance.h"
#include "mc/client/gui/CaretMeasureData.h"
#include "mc/client/gui/Font.h"
#include "mc/client/gui/FontHandle.h"
#include "mc/client/gui/TextAlignment.h"
#include "mc/client/gui/TextMeasureData.h"
#include "mc/client/gui/controls/UIMaterialType.h"
#include "mc/client/gui/controls/renderers/InventoryItemRenderer.h"
#include "mc/client/gui/screens/BatchClippingState.h"
#include "mc/client/gui/screens/BatchKey.h"
#include "mc/client/gui/screens/ComponentRenderBatch.h"
#include "mc/client/gui/screens/UIBatchType.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/actor/ItemRenderChunkType.h"
#include "mc/client/renderer/actor/ItemRenderer.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/math/Color.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/input/RectangleArea.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTextureData.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemStack.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <new>
#include <vector>

namespace uncrafting::ui {

mce::Color c(float r, float g, float b, float a) { return mce::Color{r, g, b, a}; }

namespace {

Font& uiFont(MinecraftUIRenderContext& ctx) {
    auto handle = ctx.mClient.getFontHandle();
    return *handle.mDefaultFont;
}

// 原版物品槽渲染器分批用的渲染 chunk 类型。
constexpr int CHUNK_BLOCK = 0;
constexpr int CHUNK_FLAT  = 2;

/// 一个按原版物品槽方式配置好的 ComponentRenderBatch。
class ItemMeshBatch {
public:
    ItemMeshBatch(int chunk, int depth, float alpha) {
        std::memset(mStorage, 0, sizeof(mStorage));
        auto& batch = get();
        alignas(BatchClippingState) std::byte clip[sizeof(BatchClippingState)]{};
        auto* key = ::new (std::addressof(batch.mBatchKey.get()))
            BatchKey(depth, alpha, *std::launder(reinterpret_cast<BatchClippingState*>(clip)));
        key->mBatchType      = UIBatchType::SharedMesh;
        key->mUIMaterialType = UIMaterialType::Item;
        auto& textures       = key->mResourceLocations.get();
        setLocation(textures[0], chunk == CHUNK_BLOCK ? "atlas.terrain" : "atlas.items");
        batch.mIsDirty                = true;
        batch.mRequiresPreRenderSetup = false;
        batch.mRenderPass             = 0;
        ::new (std::addressof(batch.mCustomRenderInstances.get())) std::vector<CustomRenderComponent*>();
        ::new (std::addressof(batch.mSpriteInstances.get())) std::vector<SpriteComponent*>();
        ::new (std::addressof(batch.mTextInstances.get())) std::vector<TextComponent*>();
    }
    ~ItemMeshBatch() { std::destroy_at(&get()); }
    ItemMeshBatch(ItemMeshBatch const&)            = delete;
    ItemMeshBatch& operator=(ItemMeshBatch const&) = delete;

    ComponentRenderBatch& get() { return *std::launder(reinterpret_cast<ComponentRenderBatch*>(mStorage)); }

private:
    static void setLocation(ResourceLocation& loc, char const* path) {
        std::destroy_at(&loc);
        ::new (&loc) ResourceLocation(Core::PathView(path));
    }
    alignas(ComponentRenderBatch) std::byte mStorage[sizeof(ComponentRenderBatch)];
};

struct ItemCmd {
    ItemStack stack;
    float     x, y, scale;
};

std::vector<ItemCmd> gItemCmds;

float durabilityRatio(ItemStack const& stack) {
    if (!stack.mItem || !stack.isDamageableItem() || !stack.isDamaged()) return -1;
    short maxDamage = stack.mItem->getMaxDamage();
    if (maxDamage <= 0) return -1;
    float remaining = static_cast<float>(maxDamage - stack.getDamageValue());
    return std::clamp(remaining / static_cast<float>(maxDamage), 0.f, 1.f);
}

} // namespace

void drawText(MinecraftUIRenderContext& ctx, std::string const& s, float x, float y, float scale, mce::Color color) {
    auto& font = uiFont(ctx);
    float w    = static_cast<float>(ctx.getLineLength(font, s, scale, false));
    RectangleArea    rect{x, x + w + 2, y, y + 9.f * scale + 2};
    TextMeasureData  measure{scale, 0.f, false, false, false, ::ui::TextAlignment::Left};
    CaretMeasureData caret{-1, false};
    ctx.drawText(font, rect, std::string{s}, color, color.a, ::ui::TextAlignment::Left, measure, caret);
}

float measureText(MinecraftUIRenderContext& ctx, std::string const& s, float scale) {
    auto& font = uiFont(ctx);
    return static_cast<float>(ctx.getLineLength(font, s, scale, false));
}

void queueItem(std::string const& typeName, float x, float y, float scale, int damage) {
    ItemStack stack;
    stack.reinit(typeName, 1, 0);
    if (damage > 0) stack.setDamageValue(static_cast<short>(damage));
    if (!stack.isNull() && stack.mItem) {
        stack.mShowPickUp  = false;
        stack.mWasPickedUp = false;
        stack.mPickupTime  = std::chrono::steady_clock::time_point{};
        gItemCmds.push_back({stack, x, y, scale});
    }
}

void flushItems(MinecraftUIRenderContext& ctx) {
    if (gItemCmds.empty()) {
        return;
    }
    auto* renderer = ctx.mClient.getItemRenderer();
    if (renderer == nullptr) {
        gItemCmds.clear();
        return;
    }

    BaseActorRenderContext rc(ctx.mScreenContext, ctx.mClient, ctx.mClient.getMinecraftGame_DEPRECATED());

    auto direct = [&](ItemCmd const& cmd, bool foil) {
        renderer->renderGuiItemNew(rc, cmd.stack, 0, cmd.x, cmd.y, foil, 1.f, 1.f, cmd.scale, 0);
    };

    std::vector<int> chunks(gItemCmds.size());
    for (std::size_t i = 0; i < gItemCmds.size(); ++i) {
        chunks[i] = gItemCmds[i].stack.mItem->isGlint(gItemCmds[i].stack)
                        ? -1
                        : static_cast<int>(InventoryItemRenderer::getRenderTypeFromItem(gItemCmds[i].stack));
    }

    for (std::size_t i = 0; i < gItemCmds.size(); ++i) {
        if (chunks[i] == -1) {
            direct(gItemCmds[i], false);
            direct(gItemCmds[i], true);
        }
    }

    for (int chunk : {CHUNK_BLOCK, CHUNK_FLAT}) {
        bool any = false;
        for (std::size_t i = 0; i < gItemCmds.size() && !any; ++i) any = chunks[i] == chunk;
        if (!any) continue;
        ItemMeshBatch batch(chunk, 0, 1.f);
        ctx.beginSharedMeshBatch(batch.get());
        for (std::size_t i = 0; i < gItemCmds.size(); ++i) {
            if (chunks[i] != chunk) continue;
            auto const& cmd = gItemCmds[i];
            renderer->renderGuiItemInChunk(
                rc,
                static_cast<ItemRenderChunkType>(chunk),
                cmd.stack,
                cmd.x,
                cmd.y,
                1.f,
                chunk == CHUNK_BLOCK ? 0.f : 1.f,
                cmd.scale,
                0,
                false,
                0,
                std::nullopt
            );
        }
        ctx.endSharedMeshBatch(batch.get());
    }

    for (std::size_t i = 0; i < gItemCmds.size(); ++i) {
        if (chunks[i] != -1 && chunks[i] != CHUNK_BLOCK && chunks[i] != CHUNK_FLAT) direct(gItemCmds[i], false);
    }

    for (auto const& cmd : gItemCmds) {
        float ratio = durabilityRatio(cmd.stack);
        if (ratio < 0) continue;
        float x = cmd.x + 2 * cmd.scale, y = cmd.y + 13 * cmd.scale;
        ctx.fillRectangle(RectangleArea{x, x + 13 * cmd.scale, y, y + 2 * cmd.scale}, c(0.f, 0.f, 0.f, 1.f), 1.f);
        ctx.fillRectangle(
            RectangleArea{x, x + 13 * cmd.scale * ratio, y, y + cmd.scale},
            c(1.f - ratio, ratio, 0.f, 1.f),
            1.f
        );
    }
    ctx.flushImages(c(1.f, 1.f, 1.f, 1.f), 1.f, HashedString{"ui_fillColor"});

    gItemCmds.clear();
}

void drawTexture(MinecraftUIRenderContext& ctx, std::string const& path, Rect const& r, Rect const& uv) {
    auto  tex  = ctx.getTexture(ResourceLocation(Core::PathView(path)), false);
    auto* data = tex.mClientTexture.get();
    if (data == nullptr) {
        return;
    }
    ctx.drawImage(data->mClientTexture, {r.x, r.y}, {r.w, r.h}, {uv.x, uv.y}, {uv.w, uv.h}, false);
    ctx.flushImages(c(1.f, 1.f, 1.f, 1.f), 1.f, HashedString{"ui_flush"});
}

} // namespace uncrafting::ui

#endif // UT_CLIENT

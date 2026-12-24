#pragma once

// 拆解台 companion 协议：LeviLamina 运行时数据包，在服务端模组与客户端模组之间传输。
//
// 每个数据包都带协议版本（u16）与 JSON body。数据包只会发给已宣告 companion 的客户端
// （客户端先发 HelloPacket，服务端回 WelcomePacket），所以原版客户端永远看不到这些包。
// 客户端 -> 服务端的 body 受 kMaxClientBody 限制。
//
// 方向：
//   client -> server: Hello, ScreenAction
//   server -> client: Welcome, ScreenOpen, ScreenUpdate, ScreenClose

#include <cstdint>
#include <string>

#include "ll/api/network/packet/Packet.h"

#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

#include "nlohmann/json.hpp"

#include "uncrafting/Common.h"

namespace uncrafting::net {

/// 服务端接受的最大 JSON body（36 格背包 + 9 格配方远小于此）。
inline constexpr std::uint64_t kMaxBody = 1024u * 1024u;
/// 客户端接受的最大 JSON body（动作很小，保持解析开销低）。
inline constexpr std::uint64_t kMaxClientBody = 16u * 1024u;

/// 带协议版本与 JSON body 的运行时数据包。
template <class Derived, std::uint64_t MaxBody = kMaxBody>
class JsonPacket : public ll::network::PacketBase<Derived> {
public:
    int            version = uncrafting::kProtocolVersion;
    nlohmann::json body    = nlohmann::json::object();

    JsonPacket() = default;
    explicit JsonPacket(nlohmann::json b) : body(std::move(b)) {}

    void write(BinaryStream& stream) const override {
        stream.writeUnsignedShort(static_cast<ushort>(version), "version", "");
        stream.writeString(body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "body", "");
    }

    [[nodiscard]] Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto v = stream.getUnsignedShort();
        if (!v) return nonstd::make_unexpected(v.error());
        version = v.value();
        auto s  = stream.getString(MaxBody);
        if (!s) return nonstd::make_unexpected(s.error());
        body = nlohmann::json::parse(s.value(), nullptr, false);
        return {};
    }

    /// 协议版本一致且 body 是 JSON object。
    [[nodiscard]] bool valid() const { return version == uncrafting::kProtocolVersion && body.is_object(); }
};

// client -> server
class HelloPacket : public JsonPacket<HelloPacket, kMaxClientBody> {
    using JsonPacket::JsonPacket;
};
class ScreenActionPacket : public JsonPacket<ScreenActionPacket, kMaxClientBody> {
    using JsonPacket::JsonPacket;
};

// server -> client
class WelcomePacket : public JsonPacket<WelcomePacket> {
    using JsonPacket::JsonPacket;
};
class ScreenOpenPacket : public JsonPacket<ScreenOpenPacket> {
    using JsonPacket::JsonPacket;
};
class ScreenUpdatePacket : public JsonPacket<ScreenUpdatePacket> {
    using JsonPacket::JsonPacket;
};
class ScreenClosePacket : public JsonPacket<ScreenClosePacket> {
    using JsonPacket::JsonPacket;
};

} // namespace uncrafting::net

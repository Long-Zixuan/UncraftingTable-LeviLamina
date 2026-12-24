add_rules("mode.debug", "mode.release")

add_repositories("levimc-repo https://github.com/LiteLDev/xmake-repo.git")

option("target_type")
    set_default("client") -- client: LeviLauncher + LeviLamina 客户端；server: 专用服务器
    set_showmenu(true)
    set_values("server", "client")
option_end()

-- 锁定到客户端 Minecraft 26.60 对应的 LeviLamina 26.60.x。
-- 必须使用精确版本：`26.60.*` 会解析到更新版本，并连带要求尚未离线缓存的
-- bedrock-runtime-data 版本，导致无网络时无法配置工程。
add_requires("levilamina 26.60.13", {configs = {target_type = get_config("target_type")}})

add_requires("levibuildscript")
add_requires("nlohmann_json v3.12.0")

if not has_config("vs_runtime") then
    set_runtimes("MD")
end

target("UncraftingTable")
    set_version("1.1.0")
    add_rules("@levibuildscript/linkrule")
    add_rules("@levibuildscript/modpacker")
    if is_plat("windows") then
        add_defines("NOMINMAX", "UNICODE", "_HAS_CXX23=1")
        set_exceptions("none") -- 避免与 /EHa 冲突
        add_cxflags("/EHa", "/utf-8", "/W4", "/w44265", "/w44289", "/w44296", "/w45263", "/w44738", "/w45204")
        add_cxflags(
            "/EHs",
            "-Wno-microsoft-cast",
            "-Wno-invalid-offsetof",
            "-Wno-c++2b-extensions",
            "-Wno-microsoft-include",
            "-Wno-overloaded-virtual",
            "-Wno-ignored-qualifiers",
            "-Wno-missing-field-initializers",
            "-Wno-potentially-evaluated-expression",
            "-Wno-pragma-system-header-outside-header",
            {tools = {"clang_cl"}}
        )
        set_toolchains("clang-cl")
    end
    add_packages("levilamina", "nlohmann_json")
    set_kind("shared")
    set_languages("c++20")
    set_symbols("debug")
    if is_config("target_type", "client") then
        add_defines("UT_CLIENT=1")
    else
        add_defines("UT_SERVER=1")
    end
    add_headerfiles("src/**.h")
    add_files("src/**.cpp")
    add_files("version.rc")
    add_includedirs("src")

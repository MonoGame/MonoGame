-- MonoGame - Copyright (C) MonoGame Foundation, Inc
-- This file is subject to the terms and conditions defined in
-- file 'LICENSE.txt', which is part of this source code package.
newoption {
    trigger = "mg-arch",
    value = "ARCH",
    description = "Target architecture (x64 or arm64)",
    default = "x64",
    allowed = {
        { "x64", "64-bit x86" },
        { "arm64", "64-bit ARM" }
    }
}

function pipeline_native()
    if os.target() == "windows" then
        filter "platforms:x64"
        architecture "x86_64"
        filter "platforms:arm64"
        architecture "ARM64"
        filter {}
        platform_target_path = "../../Artifacts/native/mgpipeline/%{cfg.system}/%{cfg.platform}/%{cfg.buildcfg}"
    else
        local target_arch = _OPTIONS["mg-arch"] or "x64"
        architecture(target_arch == "arm64" and "ARM64" or "x64")
        if os.target() == "macosx" then
            platform_target_path = "../../Artifacts/native/mgpipeline/%{cfg.system}/%{cfg.buildcfg}"
        else
            platform_target_path = "../../Artifacts/native/mgpipeline/%{cfg.system}/" .. target_arch .. "/%{cfg.buildcfg}"
        end
    end
    kind "SharedLib"
    language "C++"

    defines {   "DLL_EXPORT",
                "STB_IMAGE_IMPLEMENTATION",
                "STB_IMAGE_WRITE_IMPLEMENTATION",
                "STB_IMAGE_RESIZE_IMPLEMENTATION",
                "SLANG_STATIC" }

    filter "system:windows"
    staticruntime "On"
    runtime "Release"
    defines {"STBI_WINDOWS_UTF8", "STBIW_WINDOWS_UTF8"}
    links {
        "../../external/slang/lib/win-x64/slang-compiler.lib",
        "../../external/slang/lib/win-x64/compiler-core.lib",
        "../../external/slang/lib/win-x64/core.lib",
        "../../external/slang/lib/win-x64/miniz.lib",
        "../../external/slang/lib/win-x64/lz4.lib",
        "../../external/slang/lib/win-x64/cmark-gfm.lib",
        
        "../../external/dxc/lib/x64/dxcompiler.lib",
        "../../external/dxc/lib/x64/dxil.lib",
    }

    filter "system:linux"
    pic "On"

    filter {}
    targetdir(platform_target_path)
    targetname "mgpipeline"
    cppdialect "C++17"

    files {"include/**.h", "*.cpp", "*.h", "../monogame/common/mg_hash.cpp", "../../external/SPIRV-Reflect/spirv_reflect.c"}
    includedirs {
        "include",
        "../monogame/include",
        "../../external/stb",
        "../../external/slang/include",
        "../../external/simplecpp",
        "../../external/dxc/inc",
	"../../external/SPIRV-Reflect",
        "../monogame/external/vulkan-headers/include"
    }
    vpaths {
        ["external/*"] = { "../../external/**" }
    }
end

workspace "pipeline"
configurations {"Debug", "Release"}
if os.target() == "windows" then
    platforms { "x64", "arm64" }
end

project "mgpipeline"
pipeline_native()
filter "configurations:Debug"
defines {"DEBUG"}
symbols "On"
filter "configurations:Release"
defines {"NDEBUG"}
optimize "On"

filter "system:macosx"
buildoptions {"-arch x86_64", "-arch arm64"}
linkoptions {"-arch x86_64", "-arch arm64"}

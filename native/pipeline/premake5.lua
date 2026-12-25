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

function pipeline_libs(platform)
    local slang = { "slang-compiler", "compiler-core", "core", "miniz", "lz4", "cmark-gfm" }
    local function file(dir, name)
        if platform:find("^win%-") then
            return "../../external/" .. dir .. "/lib/" .. platform .. "/" .. name .. ".lib"
        else
            return "../../external/" .. dir .. "/lib/" .. platform .. "/lib" .. name .. ".a"
        end
    end
    local libs = {}
    for _, name in ipairs(slang) do
        table.insert(libs, file("slang", name))
    end
    table.insert(libs, file("dxc", "dxcompiler"))
    return libs
end

function pipeline_native()
    local target_arch = _OPTIONS["mg-arch"] or "x64"
    if os.target() == "windows" then
        filter "platforms:x64"
        architecture "x86_64"
        filter "platforms:arm64"
        architecture "ARM64"
        filter {}
        platform_target_path = "../../Artifacts/native/mgpipeline/%{cfg.system}/%{cfg.platform}/%{cfg.buildcfg}"
    else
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

    -- Windows    
    filter "system:windows"
    staticruntime "On"
    runtime "Release"
    defines {"STBI_WINDOWS_UTF8", "STBIW_WINDOWS_UTF8"}
    filter { "system:windows", "platforms:x64" }
    links (pipeline_libs("win-x64"))
    filter { "system:windows", "platforms:arm64" }
    links (pipeline_libs("win-arm64"))

    -- Linux
    filter "system:linux"
    pic "On"
    linkgroups "On"
    links (pipeline_libs("linux-" .. target_arch))
    links { "pthread", "dl" }

    -- MacOS
    filter "system:macosx"
    links (pipeline_libs("osx-universal"))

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
        "../../external/dxc/include/dxc",
	    "../../external/SPIRV-Reflect",
        "../monogame/external/vulkan-headers/include"
    }
    vpaths {
        ["external/*"] = { "../../external/**" }
    }

    filter "system:not windows"
    includedirs { "../../external/dxc/include/nix" }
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

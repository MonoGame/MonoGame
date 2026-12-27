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

local slang_lib_names = { "slang-compiler", "compiler-core", "core", "miniz", "lz4", "cmark-gfm" }

function pipeline_windows_libs(platform)
    local libs = {}
    for _, name in ipairs(slang_lib_names) do
        table.insert(libs, "../../external/slang/lib/" .. platform .. "/" .. name .. ".lib")
    end
    table.insert(libs, "../../external/dxc/lib/" .. platform .. "/dxcompiler.lib")
    return libs
end


function pipeline_unix_libdirs(platform)
    return {
        "../../external/slang/lib/" .. platform,
        "../../external/dxc/lib/" .. platform,
    }
end

function pipeline_unix_libs()
    local libs = {}
    for _, name in ipairs(slang_lib_names) do
        table.insert(libs, name)
    end
    table.insert(libs, "dxcompiler")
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
    links (pipeline_windows_libs("win-x64"))
    filter { "system:windows", "platforms:arm64" }
    links (pipeline_windows_libs("win-arm64"))

    -- Linux
    filter "system:linux"
    pic "On"
    linkgroups "On"
    libdirs (pipeline_unix_libdirs("linux-" .. target_arch))
    links (pipeline_unix_libs())
    links { "pthread", "dl" }
    linkoptions { "-static-libstdc++", "-static-libgcc" }

    -- MacOS
    filter "system:macosx"
    libdirs (pipeline_unix_libdirs("osx-universal"))
    links (pipeline_unix_libs())
    linkoptions { "-Wl,-dead_strip", "-Wl,-headerpad_max_install_names" }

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

// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

// This code is auto generated, don't modify it by hand.
// To regenerate it run: Tools/MonoGame.Generator.CTypes

#pragma once

#include "api_common.h"

struct MGCP_EffectOptions
{
    void* EffectFilePath;
    void* Defines;
    void* ProfileOrPlatform;
    mgbool Debug;
    void* DebugSymbolPath;
};

struct MGCP_Effect
{
    mgint Size;
    mgint Version;
    void* bytecode;
    void* errorsAndWarnings;
    void* handle;
    void* dependencies;
    void* additionalOutputFiles;
};

struct MGCP_Bitmap
{
    mgint width;
    mgint height;
    MGTextureType type;
    MGTextureFormat format;
    void* data;
};


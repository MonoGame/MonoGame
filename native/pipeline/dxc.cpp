// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

#include "dxc.h"

#include <memory>


Dxc::Dxc()
{
	HRESULT hr;
	hr = DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(_utils.ppv()));
	if (FAILED(hr))
		return;

	hr = DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(_compiler.ppv()));
	if (FAILED(hr))
		return;

	DxcCreateInstance(CLSID_DxcContainerBuilder, IID_PPV_ARGS(_builder.ppv()));
	if (FAILED(hr))
		return;
}

Dxc::~Dxc()
{
	_builder = nullptr;
	_compiler = nullptr;
	_utils = nullptr;
}

Dxc* Dxc::GetInstance()
{
	// This is destroyed with the thread.
	thread_local Dxc instance;
	return &instance;
}


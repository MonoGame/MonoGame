// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

#pragma once

#ifdef _WIN32
#include <combaseapi.h>
#endif

// Stuff for COM light DXC API.
#ifndef STDMETHODCALLTYPE
#define STDMETHODCALLTYPE
#endif
#ifndef STDMETHODVCALLTYPE
#define STDMETHODVCALLTYPE
#endif
#ifndef STDAPICALLTYPE
#define STDAPICALLTYPE
#endif
#ifndef Interface
#define Interface struct
#endif

#include <dxcapi_static.h>
#include <d3d12shader_static.h>


template <typename T>
class DxcPtr
{
private:
	T* _ptr;

public:
	DxcPtr() noexcept
	{
		_ptr = nullptr;
	}

	DxcPtr(T* ptr) noexcept
	{
		_ptr = ptr;
	}

	DxcPtr(const DxcPtr& p) = delete;
	DxcPtr& operator=(const DxcPtr&) = delete;

	~DxcPtr()
	{
		if (_ptr)
			_ptr->Release();
	}

	operator T* () noexcept
	{
		return _ptr;
	}

	T* operator ->() noexcept
	{
		return _ptr;
	}

	operator T** () noexcept
	{
		return &_ptr;
	}

	operator bool() noexcept
	{
		return _ptr != nullptr;
	}


	// Called from COM calls that will assign a new ptr.
	T** ppv()
	{
		// Release first.
		if (_ptr)
			_ptr->Release();

		return &_ptr;
	}

	DxcPtr& operator=(T* ptr)
	{
		if (_ptr)
			_ptr->Release();
		_ptr = ptr;

		return *this;
	}

	bool operator == (std::nullptr_t) noexcept
	{
		return _ptr == nullptr;
	}

	bool operator != (std::nullptr_t) noexcept
	{
		return _ptr != nullptr;
	}
};


class Dxc
{
protected:
	DxcPtr<IDxcUtils> _utils;
	DxcPtr<IDxcCompiler3> _compiler;
	DxcPtr<IDxcContainerBuilder> _builder;

	static Dxc* GetInstance();

	Dxc();
	~Dxc();

public:

	static IDxcUtils* Utils() { return GetInstance()->_utils; }
	static IDxcCompiler3* Compiler() { return GetInstance()->_compiler; }

	static bool IsOk() { return Utils() && Compiler(); }
};

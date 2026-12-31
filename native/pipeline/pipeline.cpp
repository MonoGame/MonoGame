// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.


// Fix when building with older versions of VS 2022.
#if defined(_MSC_VER) && _MSC_VER < 1940
#include <cstddef>
#include <cstring>

extern "C" size_t __stdcall __std_find_last_of_trivial_pos_1(
	const void* _Haystack, size_t _Haystack_length,
	const void* _Needle, size_t _Needle_length) noexcept
{
	const auto* haystack = static_cast<const unsigned char*>(_Haystack);
	const auto* needle = static_cast<const unsigned char*>(_Needle);
	for (size_t i = _Haystack_length; i > 0; --i) {
		if (std::memchr(needle, haystack[i - 1], _Needle_length) != nullptr) {
			return i - 1;
		}
	}
	return static_cast<size_t>(-1);
}
#endif

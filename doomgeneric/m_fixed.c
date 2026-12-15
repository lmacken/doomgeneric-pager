//
// Copyright(C) 1993-1996 Id Software, Inc.
// Copyright(C) 2005-2014 Simon Howard
//
// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2
// of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// DESCRIPTION:
//	Fixed point implementation.
//

#include "stdlib.h"

#include "doomtype.h"
#include "i_system.h"

#include "m_fixed.h"

//
// When INLINE_FIXED_MATH is defined, these functions are provided as
// static inline in m_fixed.h instead. This file is still compiled but
// the functions are excluded to avoid duplicate symbols.
//
#ifndef INLINE_FIXED_MATH

fixed_t
FixedMul
( fixed_t	a,
  fixed_t	b )
{
#ifdef __mips_dsp
    // The Pager's 24KEc has the DSP extension: the product goes to one of
    // its accumulators and the 32 bits wanted are taken out of the middle
    // of it, two instructions where the plain expression compiles to six
    // (multiply, fetch the two halves, shift each, join them).
    return __builtin_mips_extr_w (__builtin_mips_mult (a, b), FRACBITS);
#else
    return ((int64_t) a * (int64_t) b) >> FRACBITS;
#endif
}

//
// FixedDiv, C version.
//

fixed_t FixedDiv(fixed_t a, fixed_t b)
{
    if ((abs(a) >> 14) >= abs(b))
    {
	return (a^b) < 0 ? INT_MIN : INT_MAX;
    }
    else
    {
	int64_t result;

	result = ((int64_t) a << 16) / b;

	return (fixed_t) result;
    }
}

#endif // !INLINE_FIXED_MATH


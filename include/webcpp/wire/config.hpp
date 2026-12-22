// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_CONFIG_HPP
#define WEBCPP_WIRE_CONFIG_HPP

#include <webcpp/config.hpp>

#ifdef __MRDOCS__
/** Suppress the throwing convenience overloads of Wire. */
#define WEBCPP_WIRE_NO_EXCEPTIONS
#undef WEBCPP_WIRE_NO_EXCEPTIONS
#endif

#if !defined(WEBCPP_HAS_EXCEPTIONS) && !defined(WEBCPP_WIRE_NO_EXCEPTIONS)
#define WEBCPP_WIRE_NO_EXCEPTIONS
#endif

#endif  // WEBCPP_WIRE_CONFIG_HPP

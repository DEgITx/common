#pragma once

// Symbol export of the library's API for a shared build (ADR 0020).
//
// libdegitx is a set of static libraries by default; DEGITX_SHARED (from <degitx/config.hpp>) is 1
// when it was built as one shared library, degitx.dll / libdegitx.so / libdegitx.dylib, that
// holds every component. The macros below are empty in a static build.
//
// What gets a macro, in public headers (everything a consumer can reach):
//   - DEGITX_API on every function that is defined out of line (in a .cpp): free functions,
//     member functions, constructors and destructors, also private ones and those in detail
//     namespaces, because inline code and templates in headers may call them. Inline,
//     constexpr, defaulted, deleted and pure virtual functions and templates get none.
//   - DEGITX_API on a whole class instead of its members when its vtable or type_info must be
//     shared with consumers: a polymorphic class with an out-of-line virtual function that
//     consumers derive from or construct (async::Clock). Its members then get no macro (MSVC
//     rejects both). Other classes are annotated member by member: exporting a class on Windows
//     exports its inline members too and warns (C4251) about every standard-library member.
//   - DEGITX_API_FRIEND on a friend declaration that redeclares a DEGITX_API function: MSVC
//     requires the same DLL linkage on every declaration, GCC ignores visibility on friends with
//     a warning. A function first declared as a friend must be declared at namespace scope (with
//     DEGITX_API) before the class; a hidden friend defined out of line becomes an inline friend
//     that calls an exported member.
//   - Members of a class template defined out of line and explicitly instantiated in a .cpp
//     (metrics::Family) get DEGITX_API on their declarations in the template; the header names
//     the instantiations with `extern template`. Such a template has no inline members: GCC
//     without optimization does not instantiate them in the consumer and calls the library's
//     copy, which -fvisibility-inlines-hidden hides. GCC and Clang give the members of an
//     instantiation the visibility of the instantiation (hidden) whatever their own attributes
//     say, so the `extern template` declaration carries DEGITX_API_EXTERN_TEMPLATE and the
//     instantiation in the .cpp DEGITX_API_INSTANTIATION (libc++ does the same with its
//     _LIBCPP_EXTERN_TEMPLATE_TYPE_VIS / _LIBCPP_CLASS_TEMPLATE_INSTANTIATION_VIS).
// No mutable data is exported: process-wide state is reached through functions
// (log::add_sink, metrics::default_registry), and public headers hold no inline variables or
// function-local statics, which a shared build would duplicate in every module.
//
// DEGITX_BUILDING_LIBRARY is defined (privately) only while compiling the library's own sources.

#include <degitx/config.hpp>

#if DEGITX_SHARED
#if defined(_WIN32)
#if defined(DEGITX_BUILDING_LIBRARY)
#define DEGITX_API __declspec(dllexport)
#else
#define DEGITX_API __declspec(dllimport)
#endif
#define DEGITX_API_FRIEND DEGITX_API
// The members' own dllexport/dllimport suffice; exporting the whole instantiation would export
// its inline members too.
#define DEGITX_API_EXTERN_TEMPLATE
#define DEGITX_API_INSTANTIATION
#else
// The library is compiled with -fvisibility=hidden: only what is marked is exported.
#define DEGITX_API __attribute__((visibility("default")))
#define DEGITX_API_FRIEND
#define DEGITX_API_EXTERN_TEMPLATE __attribute__((visibility("default")))
#if defined(__clang__)
#define DEGITX_API_INSTANTIATION __attribute__((visibility("default")))
#else
// GCC takes the visibility from the `extern template` declaration the .cpp has already seen.
#define DEGITX_API_INSTANTIATION
#endif
#endif
#else
#define DEGITX_API
#define DEGITX_API_FRIEND
#define DEGITX_API_EXTERN_TEMPLATE
#define DEGITX_API_INSTANTIATION
#endif

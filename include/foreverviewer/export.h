#ifndef FOREVERVIEWER_EXPORT_H
#define FOREVERVIEWER_EXPORT_H

// FOREVERVIEWER_API marks the C++ API (embed.h, assets.h) that the shared
// libraries export. Hosts linking a shared library define
// FOREVERVIEWER_RENDER_SHARED (the CMake package and pkg-config files do).

#if defined(_WIN32)
#  if defined(FOREVERVIEWER_RENDER_BUILD_SHARED)
#    define FOREVERVIEWER_API __declspec(dllexport)
#  elif defined(FOREVERVIEWER_RENDER_SHARED)
#    define FOREVERVIEWER_API __declspec(dllimport)
#  else
#    define FOREVERVIEWER_API
#  endif
#elif defined(__GNUC__)
#  define FOREVERVIEWER_API __attribute__((visibility("default")))
#else
#  define FOREVERVIEWER_API
#endif

#endif

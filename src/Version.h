#pragma once
// The version of this build: a release tag like "v1.2" (set by CMake's CRAFTMINE_VERSION), or "dev".
#ifndef CRAFTMINE_VERSION
#define CRAFTMINE_VERSION "dev"
#endif

namespace Version {
    constexpr const char* CURRENT = CRAFTMINE_VERSION;
}

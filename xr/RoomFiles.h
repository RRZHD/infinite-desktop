#pragma once
#include "xr/Platform.h"
#include <fstream>
inline fs::path RoomRuntime() {
    wchar_t file[32768]{};
    GetModuleFileNameW(nullptr,file,32768);
    return fs::path(file).parent_path() / L"xreal-room";
}
inline std::vector<char> ReadFileBytes(const fs::path& name) {
    std::ifstream f(name,std::ios::binary);
    return {std::istreambuf_iterator<char>(f),{}};
}
inline void WriteFileBytes(const fs::path& name,const void* bytes,size_t size) {
    std::ofstream f(name,std::ios::binary);
    f.exceptions(std::ios::badbit | std::ios::failbit);
    f.write(static_cast<const char*>(bytes),size);
}

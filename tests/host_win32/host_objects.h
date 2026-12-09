// Minimal objects.h stub for compiling dd2d9's blitcore.cpp and fourcc.cpp natively on Linux.
#pragma once
#include "common.h"

namespace dd2d9 {

struct Buffer {
    int w = 0, h = 0;
    LONG pitch = 0;
    Format fmt;
    uint8_t* bits = nullptr;
    uint8_t* Row(int y) const { return bits + y * pitch; }
};

class Surface {
public:
    Buffer* buf = nullptr;
    bool isPrimary = false;
    void MarkDirtyIfVisible(const RECT*) {}
    void FillCore(RECT* r, DWORD value);
};

}  // namespace dd2d9

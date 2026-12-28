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

class Clipper;
// What MarkClipsDirty tells the DirectDraw object (blitint.h).
struct DDraw {
    void NoteBlt(const Clipper*, const std::vector<RECT>&, bool) {}
};

class Surface {
public:
    DDraw* dd = nullptr;
    Clipper* clipper = nullptr;
    Buffer* buf = nullptr;
    bool isPrimary = false;
    void MarkDirtyIfVisible(const RECT*) {}
    void FillCore(RECT* r, DWORD value);
};

}  // namespace dd2d9

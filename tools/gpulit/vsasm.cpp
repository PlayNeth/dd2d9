// Assembles a vertex shader (tools/gpulit/*.vsa) into the DWORDs src/gpulit_*.inc holds:
//   i686-w64-mingw32-g++ -O1 -static -o vsasm.exe vsasm.cpp
//   wine vsasm.exe lit.vsa ../../src/gpulit_lit.inc
// With d3dcompiler_47.dll's D3DAssemble (Wine's or Windows'); the disassembly is printed.
#include <windows.h>
#include <d3dcompiler.h>
#include <stdio.h>

typedef HRESULT(WINAPI* Assemble)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, UINT, ID3DBlob**,
                                  ID3DBlob**);
typedef HRESULT(WINAPI* Disassemble)(LPCVOID, SIZE_T, UINT, LPCSTR, ID3DBlob**);

int main(int argc, char** argv) {
    if (argc != 3) return fprintf(stderr, "vsasm <in.vsa> <out.inc>\n"), 2;
    HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
    Assemble assemble = m ? reinterpret_cast<Assemble>(GetProcAddress(m, "D3DAssemble")) : nullptr;
    Disassemble disassemble = m ? reinterpret_cast<Disassemble>(GetProcAddress(m, "D3DDisassemble")) : nullptr;
    if (!assemble) return fprintf(stderr, "no D3DAssemble\n"), 1;
    FILE* f = fopen(argv[1], "rb");
    if (!f) return fprintf(stderr, "can't read %s\n", argv[1]), 1;
    static char src[1 << 20];
    const size_t n = fread(src, 1, sizeof src, f);
    fclose(f);
    ID3DBlob *code = nullptr, *err = nullptr;
    const HRESULT hr = assemble(src, n, argv[1], nullptr, nullptr, 0, &code, &err);
    if (err) fprintf(stderr, "%s\n", static_cast<const char*>(err->GetBufferPointer()));
    if (FAILED(hr)) return fprintf(stderr, "D3DAssemble: 0x%08lx\n", hr), 1;
    FILE* o = fopen(argv[2], "wb");  // (LF line ends, also under Windows)
    if (!o) return fprintf(stderr, "can't write %s\n", argv[2]), 1;
    const DWORD* w = static_cast<const DWORD*>(code->GetBufferPointer());
    const size_t k = code->GetBufferSize() / 4;
    for (size_t i = 0; i < k; i++) fprintf(o, "0x%08lx,%s", w[i], i % 8 == 7 || i + 1 == k ? "\n" : " ");
    fclose(o);
    ID3DBlob* text = nullptr;
    if (disassemble && SUCCEEDED(disassemble(code->GetBufferPointer(), code->GetBufferSize(), 0, nullptr, &text)))
        printf("%s\n", static_cast<const char*>(text->GetBufferPointer()));
    printf("%u DWORDs\n", unsigned(k));
    return 0;
}

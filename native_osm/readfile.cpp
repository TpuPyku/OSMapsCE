#include "yamaps.h"

// The biggest file read whole is a vector tile, ~1.5 MB: a damaged card's size (or 0xFFFFFFFF, not known) not taken
static const DWORD kReadMax = 8 << 20;

bool ReadWholeFile(const wchar_t* path, unsigned char** data, int* len)
{
    HANDLE h = CreateFile(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD size = GetFileSize(h, NULL);
    unsigned char* buf = size <= kReadMax ? (unsigned char*)malloc(size + 1) : NULL;
    DWORD got = 0;
    bool ok = buf && ReadFile(h, buf, size, &got, NULL) && got == size;
    CloseHandle(h);
    if (!ok) {
        free(buf);
        return false;
    }
    buf[size] = 0;
    *data = buf;
    *len = (int)size;
    return true;
}

// test_log.cpp - util.cpp's log (desktop x86): a file per boot (VestaCore vlogfile, OSMapsCE_<boot>_<date>.log on the
// PC, its clock real), its size cap into <name>.old.log, nothing written when off. In obj\log\run (emptied first).
// Exit code: the failed checks.
#include "yamaps.h"

bool ReadWholeFile(const wchar_t*, unsigned char**, int*) { return false; }   // (readfile.cpp's: the config only)

static int s_failed, s_checks;

static void Check(bool ok, const char* what)
{
    s_checks++;
    if (ok)
        return;
    s_failed++;
    printf("FAIL: %s\n", what);
}

static DWORD SizeOf(const wchar_t* path)   // 0xFFFFFFFF none
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    return GetFileAttributesEx(path, GetFileExInfoStandard, &a) ? a.nFileSizeLow : 0xFFFFFFFF;
}

static int Files(const wchar_t* mask)
{
    wchar_t p[MAX_PATH];
    _snwprintf(p, MAX_PATH, L"%s%s", g_dir, mask);
    WIN32_FIND_DATA fd;
    HANDLE f = FindFirstFile(p, &fd);
    int n = 0;
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    do
        n++;
    while (FindNextFile(f, &fd));
    FindClose(f);
    return n;
}

static void Clean()   // (a mutant's files too: read-only ones, the old-style name)
{
    static const wchar_t* masks[2] = { L"OSMapsCE*.log", L"boot.txt" };
    for (int i = 0; i < 2; i++) {
        wchar_t p[MAX_PATH], f[MAX_PATH];
        _snwprintf(p, MAX_PATH, L"%s%s", g_dir, masks[i]);
        WIN32_FIND_DATA fd;
        HANDLE h = FindFirstFile(p, &fd);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        do {
            _snwprintf(f, MAX_PATH, L"%s%s", g_dir, fd.cFileName);
            SetFileAttributes(f, FILE_ATTRIBUTE_NORMAL);
            DeleteFile(f);
        } while (FindNextFile(h, &fd));
        FindClose(h);
    }
}

int main()
{
    GetFullPathName(L"obj\\log\\run\\", MAX_PATH, g_dir, NULL);
    CreateDirectory(g_dir, NULL);
    Clean();
    wchar_t path[MAX_PATH], want[MAX_PATH], old[MAX_PATH];
    SYSTEMTIME t;
    GetLocalTime(&t);

    g_cfg.log = 0;
    LogInit();
    Log("not kept");
    Check(!LogFile(path), "off: no log's path");
    Check(Files(L"OSMapsCE_*.log") == 0, "off: no file");

    LogEnable(true);
    Check(LogFile(path) != false, "on: the log's path");
    _snwprintf(want, MAX_PATH, L"%sOSMapsCE_0001_%04u-%02u-%02u.log", g_dir, t.wYear, t.wMonth, t.wDay);
    Check(!wcscmp(path, want), "on: OSMapsCE_0001_<date>.log in the logs' folder");
    Log("line %d", 1);
    DWORD one = SizeOf(want);
    Check(one == 19, "the line written: [hh:mm:ss] line 1\\r\\n");
    Log("line %d", 2);
    Check(SizeOf(want) == 2 * one, "the next line appended");

    // grown past the cap: the next line starts a new one, the full one is its .old.log
    HANDLE h = CreateFile(want, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    SetFilePointer(h, 256 * 1024 + 1, NULL, FILE_BEGIN);
    SetEndOfFile(h);
    CloseHandle(h);
    Log("line %d", 3);
    _snwprintf(old, MAX_PATH, L"%sOSMapsCE_0001_%04u-%02u-%02u.old.log", g_dir, t.wYear, t.wMonth, t.wDay);
    Check(SizeOf(old) == 256 * 1024 + 1, "over 256 KB: it became .old.log");
    Check(SizeOf(want) == one, "over 256 KB: a new log with the line");
    h = CreateFile(want, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    SetFilePointer(h, 256 * 1024, NULL, FILE_BEGIN);
    SetEndOfFile(h);
    CloseHandle(h);
    Log("line %d", 4);
    Check(SizeOf(want) == 256 * 1024 + one, "at 256 KB still appended");

    LogEnable(false);
    Log("line %d", 5);
    Check(SizeOf(want) == 256 * 1024 + one, "off again: nothing written");
    Check(!LogFile(path), "off again: no log's path");

    Clean();
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed;
}

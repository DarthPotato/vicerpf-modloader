// Checks vicerpf_mods.dll without the game: loads it from a folder with rpf\common.rpf and a rebuilt
// store rpf\data\ttdb\ui\x.ttpf, then the stand-in title image, whose CreateFileW of a path below its
// game folder (<folder>\game, the current folder: VIctory gives the title its folder as a drive, G:\)
// must open the rebuilt copy instead, and of a store of the same name elsewhere (pack\p\...) its own.
// HARNESS_LOOSE=files adds loose files under loose\<mod>\<mount> (common:/ and platform:/, two mods with one clash),
// read through the stand-in's GetDevice; =archive also a loose whole archive below the game folder (loose\amod\g);
// =rescan also changes the folder while the game runs: a new file is read, and a removed one falls to the next mod's;
// =stream also has loose streamed files (loose\<mod>\stream): one replaces the archive's prop_a, one is added, and one
// whose RSC8 header doesn't match its length is refused. So is an empty one, one of a version the game doesn't read (over
// a game file and as a new one) and a plain file over a resource: the game's own file has to be registered then.
// =startup has the same files, registered inside the start-up packs' function: the new one has to be in when that returns.
// It also asks the stand-in for files' attributes, among them those of rpf\added\new.rpf, which only the mods folder has.
// Usage: harness.exe <folder with vicerpf_mods.dll and victory-image-test.dll> [image file name] [<folder>\game\title.exe]
// The image name is the layer's: victory-image-test.dll (default), larp-image-test.dll, darner-image-test.dll.
// With the third argument the harness copies the stand-in there as the original executable (the loader takes it
// from this process's command line) and also opens the files by their full paths, as Larp and VODKA do.
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

static const std::wstring sep(1, static_cast<wchar_t>(0x5C));

// `path` (folders made as needed) holding `text`.
static bool put(const std::wstring& path, const char* text) {
    for (size_t at = path.find(sep); at != std::wstring::npos; at = path.find(sep, at + 1)) CreateDirectoryW(path.substr(0, at).c_str(), nullptr);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    WriteFile(h, text, static_cast<DWORD>(strlen(text)), &n, nullptr);
    CloseHandle(h);
    return true;
}

// Two bytes at offset 1, read with NtReadFile itself, as Rust's seek_read does (larp's DirectStorage).
static void ntRead(HANDLE h) {
    using NtRead = LONG(NTAPI*)(HANDLE, HANDLE, void*, void*, void*, PVOID, ULONG, PLARGE_INTEGER, PULONG);
    auto nt = reinterpret_cast<NtRead>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtReadFile"));
    char buf[2];
    ULONG_PTR iosb[2] = {};
    LARGE_INTEGER at{};
    at.QuadPart = 1;
    nt(h, nullptr, nullptr, nullptr, iosb, buf, 2, &at, nullptr);
    CloseHandle(h);
}

// How many lines of the loader's log hold `text`.
static int logLines(const std::wstring& log, const char* text) {
    HANDLE h = CreateFileW(log.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return -1;
    std::string all;
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(h, buf, sizeof buf, &n, nullptr) && n) all.append(buf, n);
    CloseHandle(h);
    int count = 0;
    for (size_t at = all.find(text); at != std::string::npos; at = all.find(text, at + 1)) count++;
    return count;
}

static std::string first(HANDLE h) {
    char buf[16] = {};
    DWORD n = 0;
    ReadFile(h, buf, 15, &n, nullptr);
    CloseHandle(h);
    return std::string(buf, n);
}

// What the stand-in's GetFileAttributesW and GetFileAttributesExW say about a path (fakegame.cpp's attributesOf).
struct Attributes {
    DWORD w, wError;
    BOOL ex;
    DWORD exError;
    WIN32_FILE_ATTRIBUTE_DATA info;
};
using AttributesOf = void (*)(const wchar_t*, Attributes*);

// Windows' own answers for `path`: kernelbase's functions, which the loader's hooks on kernel32's are not in.
static Attributes windowsSays(const std::wstring& path) {
    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    static const auto w = reinterpret_cast<DWORD(WINAPI*)(LPCWSTR)>(GetProcAddress(kb, "GetFileAttributesW"));
    static const auto ex = reinterpret_cast<BOOL(WINAPI*)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID)>(GetProcAddress(kb, "GetFileAttributesExW"));
    Attributes a;
    memset(&a, 0xAB, sizeof a);
    SetLastError(1234);
    a.w = w(path.c_str());
    a.wError = GetLastError();
    SetLastError(1234);
    a.ex = ex(path.c_str(), GetFileExInfoStandard, &a.info);
    a.exError = GetLastError();
    return a;
}

// Whether the stand-in is told about `asked` what Windows says about `file`, by both functions, last errors included.
// `there`: whether `file` is meant to be there, so a test file that wasn't made doesn't pass. A miss is added to `wrong`.
static void sameAttributes(AttributesOf ask, const std::wstring& asked, const std::wstring& file, bool there, std::string& wrong) {
    Attributes got, want = windowsSays(file);
    ask(asked.c_str(), &got);
    const bool made = (want.w != INVALID_FILE_ATTRIBUTES) == there && (want.ex != FALSE) == there;
    const bool wOk = made && got.w == want.w && got.wError == want.wError;
    const bool exOk = made && got.ex == want.ex && got.exError == want.exError && memcmp(&got.info, &want.info, sizeof got.info) == 0;
    char line[600];
    snprintf(line, sizeof line, " [%S:%s%s W 0x%lX error %lu, wanted 0x%lX error %lu; ExW %d error %lu size %lu, wanted %d error %lu size %lu]",
             asked.c_str(), wOk ? "" : " W", exOk ? "" : " ExW", got.w, got.wError, want.w, want.wError, got.ex, got.exError,
             got.info.nFileSizeLow, want.ex, want.exError, want.info.nFileSizeLow);
    if (!wOk || !exOk) wrong += line;
}

// harness.exe --title <folder with vicerpf_mods.dll> <game_scarlett_master.exe>: with one loose file, maps a copy of
// the real title the way VIctory does (entry point, imports and TLS cleared, so nothing in it runs), with the .exe on
// this command line for the loader to read its layout from, and checks from the log that the loader found GetDevice,
// the local device, FixName and fiDeviceRelative's vtable in it, and hooked GetDevice. Needs the game, so not in CI.
static int checkTitle(const std::wstring& dir, const wchar_t* exe) {
    std::wstring file = dir + sep + L"loose" + sep + L"amod" + sep + L"common" + sep + L"data" + sep + L"version.txt";
    std::wstring copy = dir + sep + L"victory-image-check.dll";
    if (!CopyFileW(exe, copy.c_str(), FALSE)) { printf("FAIL: could not copy the title\n"); return 1; }
    HANDLE h = CreateFileW(copy.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    DWORD n = 0;
    ReadFile(h, &dos, sizeof dos, &n, nullptr);
    SetFilePointer(h, dos.e_lfanew, nullptr, FILE_BEGIN);
    ReadFile(h, &nt, sizeof nt, &n, nullptr);
    nt.OptionalHeader.AddressOfEntryPoint = 0;
    nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT] = {};
    nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS] = {};
    nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT] = {};
    nt.FileHeader.Characteristics |= IMAGE_FILE_DLL;
    SetFilePointer(h, dos.e_lfanew, nullptr, FILE_BEGIN);
    WriteFile(h, &nt, sizeof nt, &n, nullptr);
    CloseHandle(h);
    std::wstring streamed = dir + sep + L"loose" + sep + L"amod" + sep + L"stream" + sep + L"prop_a.zdr";
    put(file, "LOOSE-A");
    put(streamed, "STREAM");
    if (!LoadLibraryW((dir + sep + L"vicerpf_mods.dll").c_str())) { printf("FAIL: vicerpf_mods.dll did not load\n"); return 1; }
    HMODULE title = LoadLibraryW(copy.c_str());
    DeleteFileW(file.c_str());
    DeleteFileW(streamed.c_str());
    if (!title) { printf("FAIL: the title did not map (error %lu)\n", GetLastError()); return 1; }
    std::wstring log = dir + sep + L"vicerpf_mods.log";
    bool found = logLines(log, "loose files: GetDevice 1 found, local device ") == 1 && logLines(log, "FixName 1 found, 4 vtable candidates") == 1;
    bool vtable = logLines(log, "fiDeviceRelative vtable: ") == 1 && logLines(log, "fiDeviceRelative vtable: 0000000000000000") == 0;
    bool hooked = logLines(log, "GetDevice at ") == 1 && logLines(log, "RegisterStreamingFile at ") == 1 &&
                  logLines(log, "the start-up packs' function at ") == 1 && logLines(log, ": MH_OK") >= 4;
    bool streams = logLines(log, "stream: RegisterStreamingFile 1 found, the one-file registration 1 found") == 1;
    bool store = logLines(log, "the stores' lookup was not found") == 0 && logLines(log, "the resource check was not found") == 0;
    streams = streams && store;
    bool ok = found && vtable && hooked && streams;
    printf("%s: in the title, GetDevice, the local device and FixName %s, fiDeviceRelative's vtable %s, the streaming functions %s, "
           "GetDevice, RegisterStreamingFile and the start-up packs' function %s\n", ok ? "PASS" : "FAIL", found ? "found" : "NOT found", vtable ? "picked" : "NOT picked",
           streams ? "found" : "NOT found", hooked ? "hooked" : "NOT hooked");
    return ok ? 0 : 1;
}

// Whether the 18 bytes at the entry point of the image loaded from `path` are the file's, and in the title's shape
// (sub rsp,28h; call; add rsp,28h; jmp), so a check of them proves the loader hooked the start-up behind them.
static bool entryKept(HMODULE mod, const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    unsigned char head[0x1000] = {}, code[18] = {};
    DWORD n = 0;
    bool ok = ReadFile(h, head, sizeof head, &n, nullptr) && n == sizeof head;
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(head);
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(head + dos->e_lfanew);
    DWORD rva = nt->OptionalHeader.AddressOfEntryPoint;
    auto sec = IMAGE_FIRST_SECTION(nt);
    ok = ok && rva;
    for (WORD i = 0; ok && i < nt->FileHeader.NumberOfSections; i++) {
        if (rva < sec[i].VirtualAddress || rva >= sec[i].VirtualAddress + sec[i].SizeOfRawData) continue;
        SetFilePointer(h, sec[i].PointerToRawData + rva - sec[i].VirtualAddress, nullptr, FILE_BEGIN);
        ok = ReadFile(h, code, sizeof code, &n, nullptr) && n == sizeof code;
        break;
    }
    CloseHandle(h);
    static const unsigned char shape[] = {0x48, 0x83, 0xEC, 0x28, 0xE8}, tail[] = {0x48, 0x83, 0xC4, 0x28, 0xE9};
    return ok && memcmp(code, shape, 5) == 0 && memcmp(code + 9, tail, 5) == 0 &&
           memcmp(reinterpret_cast<const unsigned char*>(mod) + rva, code, sizeof code) == 0;
}

// harness.exe --vodka <folder with vicerpf_mods.dll and larp-image-vodka.dll>: the mods folder on a real drive G:
// under VODKA, whose CreateFileW (the title's import, fakevodka.dll here) turns every G:\ path into one below the game
// folder. The folder is made drive G: for this test, the loader loaded from G:\, and the title opens G:\common.rpf:
// the rebuilt G:\rpf\common.rpf has to be read, not the game's. The attributes have to be the same files', and those of
// G:\added\new.rpf the ones of the file only the mods folder has. Skipped where drive G: is in use already.
static int checkVodka(const std::wstring& dir) {
    const std::wstring g = L"G:";
    if (GetDriveTypeW((g + sep).c_str()) != DRIVE_NO_ROOT_DIR) { printf("SKIP: drive %S is in use here\n", g.c_str()); return 0; }
    put(dir + sep + L"rpf" + sep + L"common.rpf", "MOD");
    put(dir + sep + L"rpf" + sep + L"added" + sep + L"new.rpf", "ADDED");
    put(dir + sep + L"game" + sep + L"common.rpf", "ORIG");
    put(dir + sep + L"game" + sep + L"other.rpf", "OTHER");
    if (!DefineDosDeviceW(0, g.c_str(), dir.c_str())) { printf("FAIL: could not make drive %S (error %lu)\n", g.c_str(), GetLastError()); return 1; }
    SetEnvironmentVariableW(L"HARNESS_VODKA_GAME", (dir + sep + L"game").c_str());
    std::string a = "not opened", b = "not opened", n = "not opened", wrong = " not asked";
    if (LoadLibraryW((g + sep + L"vicerpf_mods.dll").c_str())) {
        if (HMODULE game = LoadLibraryW((dir + sep + L"larp-image-vodka.dll").c_str())) {
            using Open = HANDLE (*)(const wchar_t*);
            auto open = reinterpret_cast<Open>(GetProcAddress(game, "openIt"));
            a = first(open((g + sep + L"common.rpf").c_str()));
            b = first(open((g + sep + L"other.rpf").c_str()));
            n = first(open((g + sep + L"added" + sep + L"new.rpf").c_str()));
            auto ask = reinterpret_cast<AttributesOf>(GetProcAddress(game, "attributesOf"));
            wrong.clear();
            for (const std::wstring& f : {std::wstring(L"common.rpf"), L"added" + sep + L"new.rpf"}) sameAttributes(ask, g + sep + f, dir + sep + L"rpf" + sep + f, true, wrong);
            sameAttributes(ask, g + sep + L"other.rpf", dir + sep + L"game" + sep + L"other.rpf", true, wrong);
            sameAttributes(ask, g + sep + L"missing.rpf", dir + sep + L"game" + sep + L"missing.rpf", false, wrong);
        }
    }
    DefineDosDeviceW(DDD_REMOVE_DEFINITION, g.c_str(), nullptr);
    bool ok = a == "MOD" && b == "OTHER" && n == "ADDED" && wrong.empty();
    printf("%s: with the mods folder on drive %S under VODKA, common.rpf read %s, other.rpf read %s, an added one read %s, attributes %s%s\n",
           ok ? "PASS" : "FAIL", g.c_str(), a.c_str(), b.c_str(), n.c_str(), wrong.empty() ? "right" : "WRONG", wrong.c_str());
    return ok ? 0 : 1;
}

// harness.exe --badexe <folder with vicerpf_mods.dll and larp-image-test.dll> <folder>\game\bad.exe: the title's .exe
// on the command line is damaged (its e_lfanew points far past the file's end). The loader must not fault reading it:
// it hooks nothing, says so in its log, and the title opens its own common.rpf, not the rebuilt one.
static int checkBadExe(const std::wstring& dir, const wchar_t* exe) {
    put(dir + sep + L"rpf" + sep + L"common.rpf", "MOD");
    put(dir + sep + L"game" + sep + L"common.rpf", "ORIG");
    std::wstring image = dir + sep + L"larp-image-test.dll";
    if (!CopyFileW(image.c_str(), exe, FALSE)) { printf("FAIL: could not copy the stand-in to %S\n", exe); return 1; }
    HANDLE h = CreateFileW(exe, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    LONG past = 0x7FFFFF00;
    DWORD n = 0;
    SetFilePointer(h, offsetof(IMAGE_DOS_HEADER, e_lfanew), nullptr, FILE_BEGIN);
    WriteFile(h, &past, sizeof past, &n, nullptr);
    CloseHandle(h);
    std::wstring log = dir + sep + L"vicerpf_mods.log";
    if (!LoadLibraryW((dir + sep + L"vicerpf_mods.dll").c_str())) { printf("FAIL: vicerpf_mods.dll did not load\n"); return 1; }
    HMODULE game = LoadLibraryW(image.c_str());
    if (!game) { printf("FAIL: the stand-in image did not load\n"); return 1; }
    SetCurrentDirectoryW((dir + sep + L"game").c_str());
    using Open = HANDLE (*)(const wchar_t*);
    std::string a = first(reinterpret_cast<Open>(GetProcAddress(game, "openIt"))(L"common.rpf"));
    bool said = logLines(log, "the executable's headers do not read: nothing hooked") == 1;
    bool ok = a == "ORIG" && said;
    printf("%s: with a damaged .exe, the game ran, common.rpf read %s, the log %s\n", ok ? "PASS" : "FAIL", a.c_str(), said ? "says nothing was hooked" : "does NOT say nothing was hooked");
    return ok ? 0 : 1;
}

// harness.exe --twice <folder with vicerpf_mods.dll and larp-image-test.dll>: a second copy of the loader under another
// name (vicerpf_mods-0.2.4.dll beside vicerpf_mods.dll) must stand down: the first one's log keeps its start, the second
// writes vicerpf_mods-second-copy.log, and the game still reads the rebuilt common.rpf.
static int checkTwice(const std::wstring& dir) {
    put(dir + sep + L"rpf" + sep + L"common.rpf", "MOD");
    put(dir + sep + L"game" + sep + L"common.rpf", "ORIG");
    std::wstring one = dir + sep + L"vicerpf_mods.dll", two = dir + sep + L"vicerpf_mods-copy.dll";
    if (!CopyFileW(one.c_str(), two.c_str(), FALSE)) { printf("FAIL: could not copy the loader\n"); return 1; }
    if (!LoadLibraryW(one.c_str()) || !LoadLibraryW(two.c_str())) { printf("FAIL: a loader copy did not load\n"); return 1; }
    HMODULE game = LoadLibraryW((dir + sep + L"larp-image-test.dll").c_str());
    if (!game) { printf("FAIL: the stand-in image did not load\n"); return 1; }
    SetCurrentDirectoryW((dir + sep + L"game").c_str());
    using Open = HANDLE (*)(const wchar_t*);
    std::string a = first(reinterpret_cast<Open>(GetProcAddress(game, "openIt"))(L"common.rpf"));
    bool kept = logLines(dir + sep + L"vicerpf_mods.log", " rebuilt files under ") == 1;
    bool said = logLines(dir + sep + L"vicerpf_mods-second-copy.log", "did nothing: another copy of vicerpf_mods is loaded already") == 1;
    bool ok = a == "MOD" && kept && said;
    printf("%s: with two loader copies, common.rpf read %s, the first log %s, the second copy %s\n", ok ? "PASS" : "FAIL", a.c_str(),
           kept ? "kept its start" : "LOST its start", said ? "said it did nothing" : "did NOT say it did nothing");
    return ok ? 0 : 1;
}

// What a layer's other threads do while the mods load: files, the heap, reads.
static volatile LONG g_stop = 0, g_rounds = 0;
static DWORD WINAPI busy(void* path) {
    while (!g_stop) {
        first(CreateFileW(static_cast<const wchar_t*>(path), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
        InterlockedIncrement(&g_rounds);
    }
    return 0;
}

// One patch file (the loader's PatchHeader, then BYTES) for the bytes at OFFSET of a game file holding TEXT.
static void putPatch(const std::wstring& path, const std::string& text, uint64_t offset, const std::string& bytes, bool wrongStock = false, uint32_t zero = 0) {
    put(path, "");
    struct { char magic[8]; uint64_t offset, size; uint32_t length, zero; uint64_t stock; } head = {{'V', 'P', 'A', 'T', 'C', 'H', '0', '1'}, offset, text.size(),
        static_cast<uint32_t>(bytes.size()), zero, 0xCBF29CE484222325ull};
    for (char c : text.substr(static_cast<size_t>(offset), bytes.size())) head.stock = (head.stock ^ static_cast<uint8_t>(c)) * 0x100000001B3ull;
    if (wrongStock) head.stock++;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n = 0;
    WriteFile(h, &head, sizeof head, &n, nullptr);
    WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr);
    CloseHandle(h);
}

// harness.exe --mapped <folder with vicerpf_mods.dll and mapped-first-test.dll> <folder>\game\title.exe: a layer that maps
// the title and binds its imports before it loads the mods. The image's name says nothing, and its entry point and import
// directory are cleared in memory, so the loader has to know it by its .pdb's name and read the import slots from the .exe
// on the command line. Other threads run while the loader hooks. The rebuilt and the loose file have to be read, and an
// image that is mapped later must not be hooked as well. An open straight through Windows' CreateFileW, as such a layer's
// DirectStorage makes, has to give the rebuilt file too, and the new bytes of a patched one, unless it can write.
static int checkMapped(const std::wstring& dir, const wchar_t* exe) {
    const std::wstring added = L"added" + sep + L"new.rpf", g = L"G:" + sep, own = dir + sep + L"game" + sep + L"other.rpf";
    const std::wstring loose = dir + sep + L"loose" + sep + L"amod" + sep + L"common" + sep + L"data" + sep + L"version.txt";
    put(dir + sep + L"rpf" + sep + L"common.rpf", "MOD");
    put(dir + sep + L"rpf" + sep + added, "ADDED");
    put(dir + sep + L"game" + sep + L"common.rpf", "ORIG");
    put(own, "OTHER");
    put(loose, "LOOSE-A");
    const std::wstring ranges = dir + sep + L"game" + sep + L"ranges.rpf", patch = dir + sep + L"loose" + sep + L"amod" + sep + L"patch" + sep + L"ranges.rpf" + sep + L"a.bin";
    put(ranges, "0123456789");
    putPatch(patch, "0123456789", 4, "xyz");
    const std::wstring image = dir + sep + L"mapped-first-test.dll";
    if (!CopyFileW(image.c_str(), exe, FALSE)) { printf("FAIL: could not copy the stand-in to %S\n", exe); return 1; }
    SetEnvironmentVariableW(L"HARNESS_VODKA_GAME", (dir + sep + L"game").c_str());
    HMODULE game = LoadLibraryW(image.c_str());
    if (!game) { printf("FAIL: the stand-in image did not load\n"); return 1; }
    auto base = reinterpret_cast<unsigned char*>(game);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    DWORD was = 0;
    if (!VirtualProtect(nt, sizeof *nt, PAGE_READWRITE, &was)) { printf("FAIL: could not change the stand-in's headers\n"); return 1; }
    nt->OptionalHeader.AddressOfEntryPoint = 0;
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT] = {};
    VirtualProtect(nt, sizeof *nt, was, &was);
    HANDLE threads[4];
    for (HANDLE& t : threads) t = CreateThread(nullptr, 0, busy, const_cast<wchar_t*>(own.c_str()), 0, nullptr);
    while (g_rounds < 100) Sleep(1);
    const bool loaded = LoadLibraryW((dir + sep + L"vicerpf_mods.dll").c_str()) != nullptr;
    const LONG then = g_rounds;
    for (int i = 0; i < 100 && g_rounds < then + 100; i++) Sleep(50);  // the threads go on after the hooks
    const bool goOn = g_rounds >= then + 100;
    g_stop = 1;
    WaitForMultipleObjects(4, threads, TRUE, 5000);
    if (!loaded) { printf("FAIL: vicerpf_mods.dll did not load\n"); return 1; }
    const bool later = LoadLibraryW((dir + sep + L"larp-image-test.dll").c_str()) != nullptr;
    using Open = HANDLE (*)(const wchar_t*);
    auto open = reinterpret_cast<Open>(GetProcAddress(game, "openIt"));
    const std::string a = first(open((g + L"common.rpf").c_str())), b = first(open((g + L"other.rpf").c_str())), n = first(open((g + added).c_str()));
    auto windows = reinterpret_cast<decltype(&CreateFileW)>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CreateFileW"));
    auto direct = [&](const std::wstring& path, DWORD access = GENERIC_READ) { return first(windows(path.c_str(), access, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)); };
    const std::string da = direct(dir + sep + L"game" + sep + L"common.rpf"), db = direct(own);
    const std::string pt = first(open((g + L"ranges.rpf").c_str())), pw = direct(ranges), pe = direct(ranges, GENERIC_READ | GENERIC_WRITE);
    const bool patchOk = pt == "0123xyz789" && pw == "0123xyz789" && pe == "0123456789";
    std::string wrong;
    auto ask = reinterpret_cast<AttributesOf>(GetProcAddress(game, "attributesOf"));
    sameAttributes(ask, g + added, dir + sep + L"rpf" + sep + added, true, wrong);
    sameAttributes(ask, g + L"other.rpf", own, true, wrong);
    char lv[16] = "", lm[16] = "";
    auto readV = reinterpret_cast<void (*)(const char*, bool, char*)>(GetProcAddress(game, "readVirtual"));
    readV("common:/data/version.txt", true, lv);
    readV("common:/data/missing.txt", true, lm);
    DeleteFileW(loose.c_str());
    DeleteFileW(patch.c_str());
    const std::wstring log = dir + sep + L"vicerpf_mods.log";
    const int images = logLines(log, "game image at "), said = logLines(log, "the game was mapped before the mods were loaded"),
              sent = logLines(log, "open (Windows) "), reads = logLines(log, "common.rpf 0x0 +0xF");  // the title's open and the direct one
    const bool ok = a == "MOD" && b == "OTHER" && n == "ADDED" && wrong.empty() && strcmp(lv, "LOOSE-A") == 0 && strcmp(lm, "ARCHIVE") == 0 &&
                    da == "MOD" && db == "OTHER" && sent == 1 && reads == 2 && patchOk && later && goOn && images == 1 && said == 1;
    printf("%s: with the title mapped before the loader, common.rpf read %s, other.rpf read %s, an added one read %s, attributes %s%s, "
           "a loose file read %s, one no mod has %s, straight through Windows %s and %s (%d sent on, %d reads logged), a patched file read %s, straight through Windows %s, for writing too %s, images hooked %d, the other threads %s\n",
           ok ? "PASS" : "FAIL", a.c_str(), b.c_str(), n.c_str(), wrong.empty() ? "right" : "WRONG", wrong.c_str(), lv, lm, da.c_str(), db.c_str(), sent, reads, pt.c_str(), pw.c_str(), pe.c_str(), images, goOn ? "went on" : "STOPPED");
    return ok ? 0 : 1;
}

static uint64_t ticks(const FILETIME& t) { return static_cast<uint64_t>(t.dwHighDateTime) << 32 | t.dwLowDateTime; }
// the write time the loader gives; 0 when the ways of asking don't agree
static uint64_t writeTime(HANDLE h) {
    BY_HANDLE_FILE_INFORMATION i{};
    FILE_BASIC_INFO b{};
    FILETIME t{};
    if (!GetFileInformationByHandle(h, &i) || !GetFileInformationByHandleEx(h, FileBasicInfo, &b, sizeof b) || !GetFileTime(h, nullptr, nullptr, &t)) return 0;
    const uint64_t a = ticks(i.ftLastWriteTime);
    return a == static_cast<uint64_t>(b.LastWriteTime.QuadPart) && a == ticks(t) ? a : 0;
}
static uint64_t timeOnDisk(const std::wstring& path) {  // from the folder, not from an open file
    WIN32_FIND_DATAW fd{};
    HANDLE f = FindFirstFileW(path.c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) FindClose(f);
    return ticks(fd.ftLastWriteTime);
}

static bool started(BOOL read) { return read || GetLastError() == ERROR_IO_PENDING; }
static bool holds(const char* buf, const std::string& want, DWORD off, DWORD n) { return memcmp(buf, want.data() + off, n) == 0; }

// One way Windows has to tell of an overlapped read. H is a handle for it alone, closed here. BUF gets N bytes from OFF, and
// they have to be WANT's as soon as the news arrives. True when they were, and the news was right.
using Told = bool (*)(HANDLE h, char* buf, const std::string& want, DWORD off, DWORD n);

static bool toldByEvent(HANDLE h, char* buf, const std::string& want, DWORD off, DWORD n) {
    OVERLAPPED ov{};
    ov.Offset = off;
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<bool> right{false};
    std::thread waiter([&] { right = WaitForSingleObject(ov.hEvent, 5000) == WAIT_OBJECT_0 && holds(buf, want, off, n); });
    const bool ok = started(ReadFile(h, buf, n, nullptr, &ov));
    waiter.join();
    DWORD got = 0;
    const bool all = ok && right && GetOverlappedResult(h, &ov, &got, TRUE) && got == n;
    CloseHandle(ov.hEvent);
    CloseHandle(h);
    return all;
}

static bool toldByFile(HANDLE h, char* buf, const std::string& want, DWORD off, DWORD n) {
    OVERLAPPED ov{};
    ov.Offset = off;
    DWORD got = 0;
    const bool all = started(ReadFile(h, buf, n, nullptr, &ov)) && WaitForSingleObject(h, 5000) == WAIT_OBJECT_0 &&
                     GetOverlappedResult(h, &ov, &got, TRUE) && got == n && holds(buf, want, off, n);
    CloseHandle(h);
    return all;
}

static struct { int count; DWORD err, got; } g_callback;
static VOID CALLBACK callback(DWORD err, DWORD got, LPOVERLAPPED) { g_callback = {g_callback.count + 1, err, got}; }
static bool toldByCallback(HANDLE h, char* buf, const std::string& want, DWORD off, DWORD n) {
    OVERLAPPED ov{};
    ov.Offset = off;
    g_callback = {};
    const bool ok = ReadFileEx(h, buf, n, &ov, callback);
    if (ok) SleepEx(5000, TRUE);
    CloseHandle(h);
    return ok && g_callback.count == 1 && !g_callback.err && g_callback.got == n && holds(buf, want, off, n);
}

// SKIP: nothing is posted for a read that is done at once
static bool byPort(HANDLE h, char* buf, const std::string& want, DWORD off, DWORD n, bool skip) {
    const ULONG_PTR key = 77, notPosted = 78;
    HANDLE port = CreateIoCompletionPort(h, nullptr, key, 0);
    if (skip) SetFileCompletionNotificationModes(h, FILE_SKIP_COMPLETION_PORT_ON_SUCCESS);
    OVERLAPPED ov{};
    ov.Offset = off;
    std::atomic<bool> right{false};
    std::thread waiter([&] {
        DWORD got = 0;
        ULONG_PTR k = 0;
        LPOVERLAPPED o = nullptr;
        const BOOL ok = GetQueuedCompletionStatus(port, &got, &k, &o, 5000);
        right = ok && holds(buf, want, off, n) && (k == notPosted || (k == key && got == n && o == &ov));
    });
    const BOOL atOnce = ReadFile(h, buf, n, nullptr, &ov);
    const bool ok = started(atOnce);
    if (atOnce && skip) PostQueuedCompletionStatus(port, 0, notPosted, nullptr);
    waiter.join();
    DWORD got = 0;
    ULONG_PTR k = 0;
    LPOVERLAPPED o = nullptr;
    const bool again = GetQueuedCompletionStatus(port, &got, &k, &o, 0) || o;
    CloseHandle(h);
    CloseHandle(port);
    return ok && right && !again;
}
static bool toldByPort(HANDLE h, char* buf, const std::string& want, DWORD off, DWORD n) { return byPort(h, buf, want, off, n, false); }
static bool toldByPortSkip(HANDLE h, char* buf, const std::string& want, DWORD off, DWORD n) { return byPort(h, buf, want, off, n, true); }

struct PoolRead { const char* buf; const std::string* want; DWORD off, n; std::atomic<int> right, done; };
static VOID CALLBACK poolDone(PTP_CALLBACK_INSTANCE, PVOID ctx, PVOID, ULONG err, ULONG_PTR got, PTP_IO) {
    auto r = static_cast<PoolRead*>(ctx);
    r->right += !err && got == r->n && holds(r->buf, *r->want, r->off, r->n);
    r->done++;
}
static bool toldByPool(HANDLE h, char* buf, const std::string& want, DWORD off, DWORD n) {
    PoolRead read{buf, &want, off, n, {0}, {0}};
    PTP_IO io = CreateThreadpoolIo(h, poolDone, &read, nullptr);
    OVERLAPPED ov{};
    ov.Offset = off;
    StartThreadpoolIo(io);
    const bool ok = started(ReadFile(h, buf, n, nullptr, &ov));
    if (!ok) CancelThreadpoolIo(io);
    for (int i = 0; ok && i < 5000 && !read.done; i++) Sleep(1);
    if (ok && !read.done) {  // the wait below would never end, and READ can't go while the callback may still come
        printf("FAIL: patched ranges: the thread pool wasn't told of a read (0x%lX +0x%lX) in 5 seconds\n", off, n);
        fflush(stdout);
        TerminateProcess(GetCurrentProcess(), 1);
    }
    WaitForThreadpoolIoCallbacks(io, FALSE);
    CloseThreadpoolIo(io);
    CloseHandle(h);
    return ok && read.right == 1 && read.done == 1;
}

// The file is closed on another thread while it is read: a read that was started is told of at the port all the same.
static bool toldWhenClosed(HANDLE h, char* buf, const std::string&, DWORD off, DWORD n) {
    HANDLE port = CreateIoCompletionPort(h, nullptr, 77, 0);
    OVERLAPPED ov{};
    ov.Offset = off;
    std::atomic<bool> go{false};
    std::thread closer([&] { while (!go) {} CloseHandle(h); });
    go = true;
    const bool ok = started(ReadFile(h, buf, n, nullptr, &ov));
    closer.join();
    DWORD got = 0;
    ULONG_PTR k = 0;
    LPOVERLAPPED o = nullptr;
    const bool told = GetQueuedCompletionStatus(port, &got, &k, &o, ok ? 5000 : 0) || o;
    CloseHandle(port);
    return told == ok;  // not started: it was closed first
}

static bool refusedAtEnd(HANDLE h, char* buf, const std::string& want, DWORD, DWORD n) {
    OVERLAPPED ov{};
    ov.Offset = static_cast<DWORD>(want.size());
    DWORD got = 0;
    const bool read = started(ReadFile(h, buf, n, &got, &ov)) && GetOverlappedResult(h, &ov, &got, TRUE);
    const bool ended = !read && GetLastError() == ERROR_HANDLE_EOF;
    CloseHandle(h);
    return ended;
}

// Overlapped reads of a patched file (64 KB, WANT with its patch at 5000 to 8000), cached and straight from the disk, told of
// in each way. Gives how many went wrong, 5 a way at most as each may wait 5 seconds; FAILED gets which.
static int asyncReads(HANDLE plain, const std::string& want, std::string* failed) {
    const struct { const char* name; Told told; } ways[] = {{"event", toldByEvent}, {"file", toldByFile}, {"callback", toldByCallback},
        {"port", toldByPort}, {"port-skip", toldByPortSkip}, {"pool", toldByPool}, {"closed", toldWhenClosed}, {"end", refusedAtEnd}};
    const struct { DWORD off, n; } spots[] = {{0, 4096}, {4096, 4096}, {0, 65536}, {8192, 4096}, {4096, 8192}};  // the fourth touches no patch
    char* buf = static_cast<char*>(VirtualAlloc(nullptr, 65536, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));  // aligned, for reads without the cache
    int bad = 0;
    for (auto& way : ways) {
        int wrong = 0;
        for (DWORD cache : {DWORD{0}, DWORD{FILE_FLAG_NO_BUFFERING}})
            for (int round = 0; round < 60; round++)
                for (auto& s : spots) {
                    if (wrong == 5) break;
                    memset(buf, 0, s.n);
                    wrong += !way.told(ReOpenFile(plain, GENERIC_READ, FILE_SHARE_READ, FILE_FLAG_OVERLAPPED | cache), buf, want, s.off, s.n);
                }
        if (wrong) *failed += std::string(way.name) + ":" + std::to_string(wrong) + " ";
        bad += wrong;
    }
    VirtualFree(buf, 0, MEM_RELEASE);
    return bad;
}

using Open = HANDLE (*)(const wchar_t*);  // the stand-in's openIt: opens as the game does

static bool readsPatched(HANDLE h, const std::string& want) {
    char buf[4096] = {};
    DWORD got = 0;
    OVERLAPPED ov{};
    ov.Offset = 4096;
    return ReadFile(h, buf, sizeof buf, &got, &ov) && got == sizeof buf && holds(buf, want, 4096, got);
}

// Duplicates of a patched file's handle read the new bytes, also once the first handle is closed.
static int duplicateReads(Open open, const std::string& want) {
    const HANDLE me = GetCurrentProcess();
    int bad = 0;
    for (DWORD closeSource : {DWORD{0}, DWORD{DUPLICATE_CLOSE_SOURCE}}) {
        HANDLE h = open(L"async.rpf"), second = nullptr, third = nullptr;
        bad += !DuplicateHandle(me, h, me, &second, 0, FALSE, DUPLICATE_SAME_ACCESS | closeSource) || !readsPatched(second, want);
        DWORD flags = 0;
        const bool closed = !GetHandleInformation(h, &flags);
        bad += closed != (closeSource != 0);
        if (!closed) CloseHandle(h);
        bad += !readsPatched(second, want) || !DuplicateHandle(me, second, me, &third, 0, FALSE, DUPLICATE_SAME_ACCESS);
        CloseHandle(second);
        bad += !readsPatched(third, want);
        CloseHandle(third);
    }
    return bad;
}

// A handle and its duplicate share the completion port, whichever of the two it was tied through, before or after.
static int duplicatePorts(HANDLE plain, const std::string& want) {
    const HANDLE me = GetCurrentProcess();
    int bad = 0;
    for (bool tiedFirst : {false, true})
        for (bool tieSecond : {false, true})
            for (bool readSecond : {false, true}) {
                HANDLE first = ReOpenFile(plain, GENERIC_READ, FILE_SHARE_READ, FILE_FLAG_OVERLAPPED), second = nullptr, port = nullptr;
                if (tiedFirst) port = CreateIoCompletionPort(first, nullptr, 77, 0);
                DuplicateHandle(me, first, me, &second, 0, FALSE, DUPLICATE_SAME_ACCESS);
                if (!tiedFirst) port = CreateIoCompletionPort(tieSecond ? second : first, nullptr, 77, 0);
                CloseHandle(readSecond ? first : second);
                HANDLE left = readSecond ? second : first;
                char buf[4096] = {};
                OVERLAPPED ov{}, *o = nullptr;
                ov.Offset = 4096;
                DWORD got = 0;
                ULONG_PTR key = 0;
                const bool ok = started(ReadFile(left, buf, sizeof buf, nullptr, &ov));
                bad += !ok || !GetQueuedCompletionStatus(port, &got, &key, &o, 2000) || got != sizeof buf || key != 77 || o != &ov || !holds(buf, want, 4096, got);
                CloseHandle(left);
                CloseHandle(port);
            }
    return bad;
}

using NtCloseFn = LONG(NTAPI*)(HANDLE);
// A copy of Windows' NtClose, made before the loader hooks it: a close the loader doesn't see. It is a bare system call,
// so it runs anywhere.
static NtCloseFn unseenClose() {
    void* code = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    memcpy(code, reinterpret_cast<const void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtClose")), 32);
    return reinterpret_cast<NtCloseFn>(code);
}

// An opening the loader doesn't see: the title's CreateFileW is kernel32's, this is the one below it.
static HANDLE openUnseen(const wchar_t* path, DWORD access, DWORD flags) {
    using CreateW = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
    static auto create = reinterpret_cast<CreateW>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CreateFileW"));
    return create(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, flags, nullptr);
}

// The other write time and the new bytes go together. A handle the loader didn't see opened gets both once it is asked for
// its time, also when it was tied to a completion port before. One that can only be asked gets the time, and a handle
// reopened from it for reading the bytes too. One that can write gets neither. SHIFTED, REAL: async.rpf's two write times.
static int unseenHandles(const std::string& stock, const std::string& want, uint64_t shifted, uint64_t real, std::string* failed) {
    int bad = 0;
    auto check = [&](bool ok, const char* what) { if (!ok) bad++, *failed += std::string(what) + " "; };
    HANDLE h = openUnseen(L"async.rpf", GENERIC_READ, 0);
    check(readsPatched(h, stock), "not-unseen");
    check(writeTime(h) == shifted && readsPatched(h, want), "read");
    CloseHandle(h);
    h = openUnseen(L"async.rpf", FILE_READ_ATTRIBUTES, 0);
    check(writeTime(h) == shifted, "ask");
    HANDLE again = ReOpenFile(h, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
    check(readsPatched(again, want) && writeTime(again) == shifted, "reopen");
    CloseHandle(again);
    CloseHandle(h);
    h = openUnseen(L"async.rpf", GENERIC_READ | GENERIC_WRITE, 0);
    check(writeTime(h) == real && readsPatched(h, stock), "write");
    CloseHandle(h);
    // the same for one the loader saw opened or reopened, whatever the right to write was asked for by
    for (DWORD access : {DWORD{FILE_GENERIC_READ | FILE_WRITE_DATA}, DWORD{FILE_GENERIC_READ | FILE_APPEND_DATA}, DWORD{MAXIMUM_ALLOWED}}) {
        const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;  // MAXIMUM_ALLOWED gives the right to delete too
        h = CreateFileW(L"async.rpf", access, share, nullptr, OPEN_EXISTING, 0, nullptr);
        check(readsPatched(h, stock) && writeTime(h) == real, "write-right");
        again = ReOpenFile(h, access, share, 0);
        check(again != INVALID_HANDLE_VALUE, "reopen-failed");
        check(readsPatched(again, stock) && writeTime(again) == real, "reopen-write-right");
        CloseHandle(again);
        CloseHandle(h);
    }

    char* buf = static_cast<char*>(VirtualAlloc(nullptr, 65536, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    for (DWORD cache : {DWORD{0}, DWORD{FILE_FLAG_NO_BUFFERING}})
        for (bool withEvent : {false, true})
            for (bool skip : {false, true})
                for (int round = 0; round < 60; round++) {
                    h = openUnseen(L"async.rpf", GENERIC_READ, FILE_FLAG_OVERLAPPED | cache);
                    HANDLE port = CreateIoCompletionPort(h, nullptr, 77, 0);
                    if (skip) SetFileCompletionNotificationModes(h, FILE_SKIP_COMPLETION_PORT_ON_SUCCESS);
                    const bool asked = writeTime(h) == shifted;
                    memset(buf, 0, 65536);
                    OVERLAPPED ov{}, *o = nullptr;
                    if (withEvent) ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                    DWORD got = 0;
                    ULONG_PTR key = 0;
                    const BOOL atOnce = ReadFile(h, buf, 65536, nullptr, &ov);
                    bool ok = asked && started(atOnce);
                    if (ok && !(atOnce && skip)) ok = GetQueuedCompletionStatus(port, &got, &key, &o, 2000) && got == 65536 && key == 77 && o == &ov;
                    ok = ok && holds(buf, want, 0, 65536) && !(GetQueuedCompletionStatus(port, &got, &key, &o, 0) || o);
                    ok = ok && (!withEvent || WaitForSingleObject(ov.hEvent, 2000) == WAIT_OBJECT_0);
                    check(ok, "port");
                    CloseHandle(h);
                    CloseHandle(port);
                    if (ov.hEvent) CloseHandle(ov.hEvent);
                    if (bad > 5) return bad;
                }
    VirtualFree(buf, 0, MEM_RELEASE);
    return bad;
}

// Threads that read one opening from its own position, half of them through a duplicate: each part of the file comes once,
// with the patches where they belong. Gives how many rounds went wrong.
static int sharedPosition(Open open, const std::string& want) {
    const size_t part = 128;
    std::vector<std::string> parts;
    for (size_t i = 0; i < want.size(); i += part) parts.push_back(want.substr(i, part));
    std::sort(parts.begin(), parts.end());
    int bad = 0;
    for (int round = 0; round < 100; round++) {
        HANDLE h = open(L"async.rpf"), second = nullptr;
        DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &second, 0, FALSE, DUPLICATE_SAME_ACCESS);
        std::vector<std::string> got[4], all;
        std::vector<std::thread> threads;
        std::atomic<bool> go{false};
        for (int t = 0; t < 4; t++)
            threads.emplace_back([&, t] {
                while (!go) {}
                char buf[part];
                for (DWORD n = 0; ReadFile(t % 2 ? second : h, buf, sizeof buf, &n, nullptr) && n;) got[t].emplace_back(buf, n);
            });
        go = true;
        for (auto& t : threads) t.join();
        for (auto& g : got) all.insert(all.end(), g.begin(), g.end());
        std::sort(all.begin(), all.end());
        bad += all != parts;
        CloseHandle(second);
        CloseHandle(h);
    }
    return bad;
}

// One thread reads an opening from its own position while another moves that in and out of the patch, through the same handle
// or a duplicate, by seeking or by reads at an offset: what is read has to be a part of the patched file, wherever it is
// from. Gives how many reads weren't.
static int movedPosition(Open open, const std::string& want) {
    static constexpr DWORD part = 128;
    std::vector<std::string> parts;
    for (size_t i = 0; i < want.size(); i += part) parts.push_back(want.substr(i, part));
    std::sort(parts.begin(), parts.end());
    int bad = 0;
    for (bool seek : {false, true})
        for (bool duplicate : {false, true}) {
            HANDLE h = open(L"async.rpf"), second = nullptr;
            DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &second, 0, FALSE, DUPLICATE_SAME_ACCESS);
            HANDLE by = duplicate ? second : h;
            std::atomic<bool> stop{false};
            std::thread mover([&] {
                char buf[part];
                for (DWORD to = 0; !stop; to = to ? 0 : 4992) {  // just before the patch's first part, and the file's start
                    LARGE_INTEGER at{};
                    at.QuadPart = to;
                    OVERLAPPED ov{};
                    ov.Offset = to ? to - part : 0;
                    DWORD n = 0;
                    if (seek) SetFilePointerEx(by, at, nullptr, FILE_BEGIN);
                    else ReadFile(by, buf, part, &n, &ov);
                }
            });
            for (int i = 0; i < 20000; i++) {
                char buf[part];
                DWORD n = 0;
                if (!ReadFile(h, buf, part, &n, nullptr)) bad++;
                else if (n) bad += !std::binary_search(parts.begin(), parts.end(), std::string(buf, n));
            }
            stop = true;
            mover.join();
            CloseHandle(second);
            CloseHandle(h);
        }
    return bad;
}

// The loader follows 4,096 handles. One more reads the game's bytes and has the real write time, and NtClose makes room again.
static int fullTable(Open open, const std::string& stock, const std::string& want, uint64_t shifted, uint64_t real) {
    auto ntClose = reinterpret_cast<NtCloseFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtClose"));
    int bad = 0;
    for (int round = 0; round < 2; round++) {
        HANDLE all[4200];
        int patched = 0;
        for (HANDLE& h : all) h = open(L"async.rpf");
        for (HANDLE h : all) {
            const uint64_t time = writeTime(h);
            const bool isPatched = readsPatched(h, want);
            patched += isPatched;
            bad += isPatched ? time != shifted : time != real || !readsPatched(h, stock);
        }
        bad += patched < 4000 || patched > 4096;
        for (HANDLE h : all) ntClose(h);
    }
    HANDLE h = open(L"async.rpf");
    bad += writeTime(h) != shifted || !readsPatched(h, want);
    CloseHandle(h);
    return bad;
}

// A patched file's handle closed behind the loader's back (unseenClose), and its value used again for another file: that file
// keeps its own bytes and write time, and so does a handle reopened from it. OTHER: what that file holds.
static int reusedValues(Open open, NtCloseFn ntClose, const std::string& other, uint64_t otherTime) {
    int bad = 0, reused = 0;
    for (int i = 0; i < 20; i++) {
        HANDLE h = open(L"big.rpf");
        ntClose(h);
        HANDLE o = CreateFileW(L"other.rpf", GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);  // not seen by the loader
        reused += o == h;
        HANDLE again = ReOpenFile(o, GENERIC_READ, FILE_SHARE_READ, 0);
        for (HANDLE f : {again, o}) {
            char buf[64] = {};
            DWORD got = 0;
            bad += writeTime(f) != otherTime || !ReadFile(f, buf, sizeof buf, &got, nullptr) || std::string(buf, got) != other;
            CloseHandle(f);
        }
    }
    return bad + !reused;  // none reused: nothing was checked
}

// harness.exe --patch <folder with vicerpf_mods.dll and larp-image-test.dll> <folder>\game\title.exe: patched ranges of the
// game's own big.rpf (loose\amod\patch\big.rpf\*.bin): whole reads, reads that hold only part of a range, sequential reads
// and a reopened handle get the new bytes; the rest of the file, the file on disk, and other files stay the game's. A patch
// made for other bytes, an overlapping one and one that is no patch file are refused. The patched file's write time has to
// be another one, the same by every way of asking; other files and a handle that can write keep the real one.
static int checkPatch(const std::wstring& dir, const wchar_t* exe) {
    const std::string stock = "0123456789ABCDEFGHIJ", want = "0123xyz789ABCDEFGHIQ";
    const std::wstring at = dir + sep + L"loose" + sep + L"amod" + sep + L"patch" + sep, game = dir + sep + L"game" + sep;
    put(game + L"big.rpf", stock.c_str());
    put(game + L"other.rpf", stock.c_str());
    putPatch(at + L"big.rpf" + sep + L"a.bin", stock, 4, "xyz");
    putPatch(at + L"big.rpf" + sep + L"b.bin", stock, 19, "Q");
    putPatch(at + L"big.rpf" + sep + L"c_overlap.bin", stock, 5, "!!!");
    putPatch(at + L"other.rpf" + sep + L"wrong.bin", stock, 0, "!!!", true);
    std::string async;
    for (int i = 0; i < 65536; i++) async += static_cast<char>('a' + (i * 7 + i / 251) % 26);
    const std::string asyncWant = async.substr(0, 5000) + std::string(3000, '#') + async.substr(8000);
    put(game + L"async.rpf", async.c_str());
    putPatch(at + L"async.rpf" + sep + L"d.bin", async, 5000, std::string(3000, '#'));
    putPatch(at + L"other.rpf" + sep + L"later.bin", stock, 0, "!!!", false, 1);
    put(at + L"other.rpf" + sep + L"nopatch.bin", "not a patch file, but long enough to hold a header");
    if (!CopyFileW((dir + sep + L"larp-image-test.dll").c_str(), exe, FALSE)) { printf("FAIL: could not copy the stand-in\n"); return 1; }
    const NtCloseFn closeUnseen = unseenClose();
    if (!LoadLibraryW((dir + sep + L"vicerpf_mods.dll").c_str())) { printf("FAIL: vicerpf_mods.dll did not load\n"); return 1; }
    HMODULE title = LoadLibraryW((dir + sep + L"larp-image-test.dll").c_str());
    if (!title) { printf("FAIL: the stand-in image did not load\n"); return 1; }
    SetCurrentDirectoryW(game.c_str());
    auto open = reinterpret_cast<Open>(GetProcAddress(title, "openIt"));
    int bad = 0;
    auto readAt = [](HANDLE h, DWORD off, DWORD n) {
        char b[64] = {};
        DWORD got = 0;
        OVERLAPPED ov{};
        ov.Offset = off;
        ReadFile(h, b, n, &got, &ov);
        return std::string(b, got);
    };
    HANDLE t = open(L"big.rpf"), u = open(L"other.rpf");
    const uint64_t told = writeTime(t), otherTold = writeTime(u);
    CloseHandle(t);
    CloseHandle(u);
    HANDLE h = open(L"big.rpf"), again = ReOpenFile(h, GENERIC_READ, FILE_SHARE_READ, 0);
    for (DWORD off = 0; off < stock.size(); off++)
        for (DWORD n = 1; n <= stock.size() + 4; n++) {
            bad += readAt(h, off, n) != want.substr(off, n);
            bad += readAt(again, off, n) != want.substr(off, n);
        }
    CloseHandle(again);
    CloseHandle(h);
    h = open(L"big.rpf");  // no offset: the file's own position
    std::string seq;
    char b[3];
    for (DWORD n = 0; ReadFile(h, b, 3, &n, nullptr) && n;) seq.append(b, n);
    CloseHandle(h);
    HANDLE o = open(L"other.rpf");
    const std::string other = readAt(o, 0, 20);
    CloseHandle(o);
    HANDLE d = CreateFileW((game + L"big.rpf").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);  // for writing too: never patched
    const std::string disk = readAt(d, 0, 20);
    const uint64_t writing = writeTime(d);
    CloseHandle(d);
    const uint64_t real = timeOnDisk(game + L"big.rpf"), otherReal = timeOnDisk(game + L"other.rpf");
    HANDLE plain = open(L"async.rpf");
    std::string failed;
    const int badAsync = asyncReads(plain, asyncWant, &failed);
    const int badDup = duplicateReads(open, asyncWant), badPort = duplicatePorts(plain, asyncWant), badReused = reusedValues(open, closeUnseen, stock, otherReal);
    const uint64_t asyncTold = writeTime(plain), asyncReal = timeOnDisk(game + L"async.rpf");
    CloseHandle(plain);  // it is not shared for writing
    std::string failedUnseen;
    const int badUnseen = asyncTold == asyncReal ? 1 : unseenHandles(async, asyncWant, asyncTold, asyncReal, &failedUnseen);
    const int badFull = fullTable(open, async, asyncWant, asyncTold, asyncReal), badShared = sharedPosition(open, asyncWant), badMoved = movedPosition(open, asyncWant);
    const bool timeOk = told && told < real && (real - told) % 10000000 == 0 && writing == real && otherTold == otherReal;
    const std::wstring log = dir + sep + L"vicerpf_mods.log";
    const bool logOk = logLines(log, ".bin: ready, ") == 3 && logLines(log, "c_overlap.bin: not used: another patch") == 1 &&
                       logLines(log, "wrong.bin: not used: the game's file is not") == 1 && logLines(log, "patch.bin: not used: it is not a patch") == 1 &&
                       logLines(log, "later.bin: not used: it is not a patch") == 1 && logLines(log, "a.bin: used, ") == 20;
    for (const wchar_t* f : {L"big.rpf\\a.bin", L"big.rpf\\b.bin", L"async.rpf\\d.bin",
                             L"big.rpf\\c_overlap.bin", L"other.rpf\\wrong.bin", L"other.rpf\\later.bin", L"other.rpf\\nopatch.bin"}) DeleteFileW((at + f).c_str());
    const bool ok = !bad && !badAsync && !badDup && !badPort && !badReused && !badUnseen && !badFull && !badShared && !badMoved && seq == want && other == stock && disk == stock && logOk && timeOk;
    printf("%s: patched ranges: wrong reads: %d by offset, %d overlapped %s, %d of duplicates, %d of duplicates at a port, %d of reused handles, %d of unseen handles %s, %d with too many handles, %d by threads at one position, %d while it is moved; sequential %s, "
           "another file %s, the file on disk %s, its write time %s, the log %s\n", ok ? "PASS" : "FAIL", bad, badAsync, failed.c_str(), badDup, badPort, badReused, badUnseen, failedUnseen.c_str(), badFull, badShared, badMoved,
           seq.c_str(), other.c_str(), disk.c_str(), timeOk ? "another one" : "WRONG", logOk ? "right" : "WRONG");
    return ok ? 0 : 1;
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    if (argc == 4 && wcscmp(argv[1], L"--patch") == 0) return checkPatch(argv[2], argv[3]);
    if (argc == 4 && wcscmp(argv[1], L"--title") == 0) return checkTitle(argv[2], argv[3]);
    if (argc == 4 && wcscmp(argv[1], L"--badexe") == 0) return checkBadExe(argv[2], argv[3]);
    if (argc == 3 && wcscmp(argv[1], L"--vodka") == 0) return checkVodka(argv[2]);
    if (argc == 3 && wcscmp(argv[1], L"--twice") == 0) return checkTwice(argv[2]);
    if (argc == 4 && wcscmp(argv[1], L"--mapped") == 0) return checkMapped(argv[2], argv[3]);
    std::wstring dir = argv[1];
    std::wstring store = L"data" + sep + L"ttdb" + sep + L"ui" + sep + L"x.ttpf";
    put(dir + sep + L"rpf" + sep + L"common.rpf", "MOD");
    put(dir + sep + L"rpf" + sep + store, "STORE");
    put(dir + sep + L"game" + sep + L"common.rpf", "ORIG");
    put(dir + sep + L"game" + sep + L"other.rpf", "OTHER");
    put(dir + sep + L"game" + sep + store, "GAMESTORE");
    put(dir + sep + L"game" + sep + L"pack" + sep + L"p" + sep + store, "PACKSTORE");
    put(dir + sep + L"rpf" + sep + L"gone.rpf", "GONE");
    put(dir + sep + L"game" + sep + L"gone.rpf", "GAMEGONE");
    // files only the mods folder has: one stays, one is removed after load like gone.rpf
    const std::wstring added = L"added" + sep + L"new.rpf", addedGone = L"added" + sep + L"gone.rpf";
    put(dir + sep + L"rpf" + sep + added, "ADDED");
    put(dir + sep + L"rpf" + sep + addedGone, "ADDEDGONE");
    // the rebuilt common.rpf's attributes and time differ from the game's, so either function shows whose it gave
    {
        const std::wstring common = dir + sep + L"rpf" + sep + L"common.rpf";
        HANDLE h = CreateFileW(common.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        const FILETIME old{0, 0x01D00000};
        SetFileTime(h, nullptr, nullptr, &old);
        CloseHandle(h);
        SetFileAttributesW(common.c_str(), FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED);
    }
    // HARNESS_SIGNED=all lists every rebuilt archive in rpf\vicerpf-signed.txt as written in place (the signature
    // check stays on); =stale lists common.rpf with another size (it goes off, as with no list)
    wchar_t mode[8] = {};
    GetEnvironmentVariableW(L"HARNESS_SIGNED", mode, 8);
    std::wstring list = dir + sep + L"rpf" + sep + L"vicerpf-signed.txt";
    DeleteFileW(list.c_str());
    if (mode[0]) {
        std::string text;
        for (const wchar_t* n : {L"common.rpf", L"gone.rpf", added.c_str(), addedGone.c_str()}) {
            WIN32_FILE_ATTRIBUTE_DATA d;
            GetFileAttributesExW((dir + sep + L"rpf" + sep + n).c_str(), GetFileExInfoStandard, &d);
            unsigned long long t = (static_cast<unsigned long long>(d.ftLastWriteTime.dwHighDateTime) << 32) | d.ftLastWriteTime.dwLowDateTime;
            unsigned long size = d.nFileSizeLow + (wcscmp(mode, L"stale") == 0 && n[0] == L'c' ? 1 : 0);
            char line[128];
            snprintf(line, sizeof line, "%S\t%lu\t%llu\n", n, size, t);
            text += line;
        }
        put(list, text.c_str());
    }
    // loose files: made for HARNESS_LOOSE, removed otherwise (the build folder is reused between runs)
    wchar_t loose[8] = {};
    GetEnvironmentVariableW(L"HARNESS_LOOSE", loose, 8);
    std::wstring lroot = dir + sep + L"loose";
    struct LooseFile { std::wstring path; const char* text; bool archive; };
    const LooseFile looseFiles[] = {
        {lroot + sep + L"amod" + sep + L"common" + sep + L"data" + sep + L"version.txt", "LOOSE-A", false},
        {lroot + sep + L"bmod" + sep + L"common" + sep + L"data" + sep + L"version.txt", "LOOSE-B", false},
        {lroot + sep + L"bmod" + sep + L"platform" + sep + L"Data" + sep + L"Other.TXT", "LOOSE-P", false},
        {lroot + sep + L"amod" + sep + L"g" + sep + L"third.rpf", "LOOSEARCH", true},
    };
    bool looseArchive = wcscmp(loose, L"archive") == 0, rescan = wcscmp(loose, L"rescan") == 0, startup = wcscmp(loose, L"startup") == 0,
         stream = startup || wcscmp(loose, L"stream") == 0;
    const std::wstring streamFiles[] = {lroot + sep + L"amod" + sep + L"stream" + sep + L"prop_a.zdr",
                                        lroot + sep + L"amod" + sep + L"stream" + sep + L"sub" + sep + L"prop_new.zdr",
                                        lroot + sep + L"bmod" + sep + L"stream" + sep + L"prop_a.zdr"};
    for (auto& f : streamFiles) {
        DeleteFileW(f.c_str());
        if (stream) put(f, "STREAM");
    }
    // a file that starts as a loose resource but whose header doesn't match its length: refused before the game sees it
    const std::wstring badStream = lroot + sep + L"amod" + sep + L"stream" + sep + L"prop_bad.zdr";
    DeleteFileW(badStream.c_str());
    if (stream) put(badStream, "RSC8\x11\x1f" "AB\x31\x01\x01\x01\x01\x01\x01\x01" "body");
    // files the loader or the game has to refuse, with the game's own kept: another version of the game (the low 4 bits of
    // the size words, with a header that fits) over prop_ver and as a new name, plain bytes over the resource prop_res, an
    // empty file. late_d's type has no store at first, so it is refused once and used the next time.
    // prop_twice is added as new, and then the game has a file of that name in its second pass.
    const std::wstring sdir = lroot + sep + L"amod" + sep + L"stream" + sep;
    const char otherVersion[] = "RSC8\x11\x1f" "AB\x12\0\0\0\x02\0\0\0" "0123456789abcdef";
    struct { const wchar_t* name; const char* bytes; DWORD size; } const refusedFiles[] = {
        {L"prop_ver.zdr", otherVersion, sizeof otherVersion - 1}, {L"prop_wrong.zdr", otherVersion, sizeof otherVersion - 1},
        {L"prop_res.zdr", "PLAIN", 5}, {L"prop_empty.zdr", "", 0}, {L"late_d.zld", "STREAM", 6}, {L"prop_twice.zdr", "STREAM", 6}};
    // a path of more than 255 bytes (100 two-byte letters): the game would cut it
    const std::wstring longStream = sdir + std::wstring(100, L'\u00e9') + sep + L"prop_long.zdr";
    DeleteFileW(longStream.c_str());
    if (stream && !put(longStream, "STREAM")) { printf("FAIL: could not write prop_long.zdr\n"); return 1; }
    for (auto& f : refusedFiles) {
        DeleteFileW((sdir + f.name).c_str());
        if (!stream) continue;
        HANDLE h = CreateFileW((sdir + f.name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD n = 0;
        if (h == INVALID_HANDLE_VALUE || !WriteFile(h, f.bytes, f.size, &n, nullptr)) { printf("FAIL: could not write %S\n", f.name); return 1; }
        CloseHandle(h);
    }
    std::wstring late = lroot + sep + L"cmod" + sep + L"common" + sep + L"data" + sep + L"late.txt";
    DeleteFileW(late.c_str());
    for (auto& f : looseFiles) {
        DeleteFileW(f.path.c_str());
        if (loose[0] && (!f.archive || looseArchive)) put(f.path, f.text);
    }
    // =archive also: one that is all zeros (a copy that stopped) is left out, one under platform gets its warning
    const std::wstring zeroRpf = lroot + sep + L"amod" + sep + L"common" + sep + L"zero.rpf", packRpf = lroot + sep + L"bmod" + sep + L"platform" + sep + L"pack.rpf";
    DeleteFileW(zeroRpf.c_str());
    DeleteFileW(packRpf.c_str());
    if (looseArchive) {
        put(packRpf, "LOOSEARCH");
        put(zeroRpf, "");
        HANDLE h = CreateFileW(zeroRpf.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD n = 0;
        if (h == INVALID_HANDLE_VALUE || !WriteFile(h, "\0\0\0\0\0\0\0", 8, &n, nullptr)) { printf("FAIL: could not write zero.rpf\n"); return 1; }
        CloseHandle(h);
    }
    put(dir + sep + L"game" + sep + L"third.rpf", "ORIG3");
    put(dir + sep + L"rpf" + sep + L"third.rpf", "");  // a copy that stopped: the loose one or the game's own is read
    bool wantOff = wcscmp(mode, L"all") != 0 || looseArchive;
    std::wstring image = dir + sep + (argc > 2 ? argv[2] : L"victory-image-test.dll");
    const wchar_t* exe = argc > 3 ? argv[3] : nullptr;
    if (exe && !CopyFileW(image.c_str(), exe, FALSE)) { printf("FAIL: could not copy the stand-in to the original executable's path\n"); return 1; }
    if (!LoadLibraryW((dir + sep + L"vicerpf_mods.dll").c_str())) { printf("FAIL: vicerpf_mods.dll did not load\n"); return 1; }
    // listed at load, removed before the game opens it (an uninstall while the game runs)
    DeleteFileW((dir + sep + L"rpf" + sep + L"gone.rpf").c_str());
    DeleteFileW((dir + sep + L"rpf" + sep + addedGone).c_str());
    HMODULE game = LoadLibraryW(image.c_str());
    if (!game) { printf("FAIL: the stand-in image did not load\n"); return 1; }
    using Open = HANDLE (*)(const wchar_t*);
    auto open = reinterpret_cast<Open>(GetProcAddress(game, "openIt"));
    SetCurrentDirectoryW((dir + sep + L"game").c_str());
    wchar_t cwd[MAX_PATH];
    GetCurrentDirectoryW(MAX_PATH, cwd);
    std::wstring gameDir(cwd);
    std::wstring drive(cwd, 2);  // "C:": "C:common.rpf" is common.rpf in the current folder, as VIctory's G:\common.rpf
    std::string a = first(open(L"common.rpf"));
    std::string d = first(open((drive + L"common.rpf").c_str()));
    std::string b = first(open(L"other.rpf"));
    std::string s = first(open((L"." + sep + store).c_str()));
    std::string p = first(open((L"pack" + sep + L"p" + sep + store).c_str()));
    std::string g = first(open(L"gone.rpf"));
    std::string third = first(open(L"third.rpf"));
    // through the stand-in's GetDevice: a loose file, its path in other case, another mount, one no mod has, a write,
    // a mount no mod uses
    using ReadV = void (*)(const char*, bool, char*);
    auto readV = reinterpret_cast<ReadV>(GetProcAddress(game, "readVirtual"));
    char lv[16], lc[16], lp[16], lm[16], lw[16], lu[16];
    readV("common:/data/version.txt", true, lv);
    readV("COMMON:/Data/Version.txt", true, lc);
    readV("platform:/data/other.txt", true, lp);
    readV("common:/data/missing.txt", true, lm);
    readV("common:/data/version.txt", false, lw);
    readV("update:/data/version.txt", true, lu);
    // a rescan: a file added and one taken out while the game runs, read again once the loader saw the change
    using RegisterArchive = const char* (*)();
    auto registerArchive = reinterpret_cast<RegisterArchive>(GetProcAddress(game, "registerArchive"));
    auto startupSets = reinterpret_cast<RegisterArchive>(GetProcAddress(game, "startupSets"));
    std::string registered = startup ? startupSets() : registerArchive();
    // a loose file with no game file of its name is added only once its type has gone quiet for 2 s, so the first
    // pass replaces prop_a (by its 64-bit key: an archive's models have no 32-bit hash) and adds nothing; the
    // second, after the pause, adds prop_new. With the start-up packs' function the first pass adds it, with no pause.
    // No loose file that is registered already is given to the game again in the second pass (raw= or arc= of its name)
    std::string firstPass;
    if (stream) {
        firstPass = registered;
        if (!startup) Sleep(2200);
        registered = registerArchive();
    }
    const char* wantRegistered = startup ? "arc=prop_b arc=tex_c arc=prop_ver arc=prop_res raw:late_d "
                                 : stream ? "raw:prop_twice raw!prop_wrong raw:prop_new arc=prop_b arc=tex_c arc=prop_ver arc=prop_res raw:late_d "
                                        : "arc:prop_a arc:prop_b arc:tex_c arc:prop_ver arc:prop_res arc!late_d ";
    // vicerpf_stream_files (the README's "For plugins"): the four files the game registered, prop_a and late_d replacing the
    // archive's, prop_new added and prop_twice both (the stand-in's types 5 and 7); not the refused ones or the second mod's prop_a. max is kept.
    struct StreamFile { char name[256]; uint32_t hash, type; uint64_t key; uint32_t index, flags; };
    static_assert(sizeof(StreamFile) == 280, "the README's layout");
    using StreamFiles = uint32_t (*)(StreamFile*, uint32_t);
    auto listFiles = reinterpret_cast<StreamFiles>(GetProcAddress(GetModuleHandleW(L"vicerpf_mods.dll"), "vicerpf_stream_files"));
    bool listOk = listFiles != nullptr;
    std::string listed;
    StreamFile got[5];
    if (listOk) {
        memset(got, 0xAB, sizeof got);
        const uint32_t count = listFiles(nullptr, 0), one = listFiles(got, 1), all = listFiles(got, 5);
        listOk = count == (stream ? 4u : 0u) && one == count && all == count && static_cast<unsigned char>(got[4].name[0]) == 0xAB;
        for (uint32_t i = 0; i < all && i < 5; i++) {
            const StreamFile& f = got[i];
            listed += std::string(f.name) + ":" + std::to_string(f.flags) + " ";
            const uint32_t want = strcmp(f.name, "prop_a") == 0 || strcmp(f.name, "late_d") == 0 ? 1u : strcmp(f.name, "prop_new") == 0 ? 2u : strcmp(f.name, "prop_twice") == 0 ? 3u : 0u;
            listOk = listOk && want && f.flags == want && f.type == (f.name[0] == 'l' ? 7u : 5u) && f.key && f.index && f.index != 0x0FFFFFFF;
        }
        for (uint32_t i = 0; listOk && i < all; i++)
            for (uint32_t j = 0; j < i; j++) listOk = listOk && got[i].index != got[j].index;
    }
    // Session loads that drop every file, each step with what has to be registered and which files the list has to hold with a
    // new index. Without the start-up packs' function the loader isn't told of a drop, so the list keeps the old index of a
    // file that doesn't come back.
    // 1: each loose file goes in again. Something else took prop_a's name first, so the game's answer for it counts, not the
    //    index from before. prop_new, which no archive has, only comes back through the start-up packs' function.
    // 2: the archive has no prop_a and no prop_twice this time. prop_twice was added as new once, so it is put back.
    //    prop_a only ever replaced the game's file: it waits, and isn't listed.
    // 3: no drop, and the archive has both again: prop_a goes in, prop_twice keeps its index.
    // 4: a drop, and from here on the stores answer for no name: every file goes in again and stays listed.
    // 5: no drop: the archive's names are asked again, as in 0.2.5, and keep their index. prop_new isn't added a second time.
    if (stream) {
        auto dropFiles = reinterpret_cast<void (*)(bool)>(GetProcAddress(game, "dropFiles"));
        auto allFiles = reinterpret_cast<void (*)()>(GetProcAddress(game, "allFiles"));
        auto takePropA = reinterpret_cast<void (*)()>(GetProcAddress(game, "takePropA"));
        auto blindStores = reinterpret_cast<void (*)()>(GetProcAddress(game, "blindStores"));
        const std::string rest = "arc:prop_b arc:tex_c arc:prop_ver arc:prop_res raw:late_d ", kept = "arc=prop_b arc=tex_c arc=prop_ver arc=prop_res ";
        // the files with a new index, then those with the one they had
        struct { std::string registered, fresh, same; } const steps[] = {
            {"raw=prop_a " + rest + "raw:prop_twice " + (startup ? "raw:prop_new " : ""), startup ? "prop_a:1 late_d:1 prop_twice:3 prop_new:2 " : "prop_a:1 late_d:1 prop_twice:3 ", startup ? "" : "prop_new:2 "},
            {rest + (startup ? "raw:prop_twice raw:prop_new " : ""), startup ? "late_d:1 prop_twice:2 prop_new:2 " : "late_d:1 ", startup ? "" : "prop_a:1 prop_twice:3 prop_new:2 "},
            {"raw:prop_a " + kept + (startup ? "" : "raw:prop_twice "), startup ? "prop_a:1 " : "prop_a:1 prop_twice:3 ", startup ? "late_d:1 prop_twice:3 prop_new:2 " : "late_d:1 prop_new:2 "},
            {"raw:prop_a " + rest + "raw:prop_twice " + (startup ? "raw:prop_new " : ""), startup ? "prop_a:1 late_d:1 prop_twice:3 prop_new:2 " : "prop_a:1 late_d:1 prop_twice:3 ", startup ? "" : "prop_new:2 "},
            {"raw=prop_a " + kept + "raw=late_d raw=prop_twice ", "", "prop_a:1 late_d:1 prop_twice:3 prop_new:2 "}};
        std::map<std::string, uint32_t> last;
        for (uint32_t i = 0; listOk && i < 4; i++) last[got[i].name] = got[i].index;
        for (int step = 0; step < 5 && listOk; step++) {
            if (step == 2) allFiles();
            else if (step < 4) dropFiles(step == 1);
            if (step == 0) takePropA();
            if (step == 3) blindStores();
            const std::string all = startup ? startupSets() : registerArchive();
            StreamFile now[5];
            const uint32_t count = listFiles(now, 5);
            std::string wrongFiles;
            size_t want = 0;
            for (const std::string* names : {&steps[step].fresh, &steps[step].same})
                for (size_t at = 0, end; (end = names->find(' ', at)) != std::string::npos; at = end + 1) {
                    const std::string file = names->substr(at, end - at), name = file.substr(0, file.size() - 2);
                    want++;
                    bool there = false;
                    for (uint32_t i = 0; i < count && i < 5; i++)  // the stand-in never gives an index twice
                        there = there || (now[i].name + (":" + std::to_string(now[i].flags)) == file &&
                                          (now[i].index != last[name]) == (names == &steps[step].fresh) && now[i].index != 0x0FFFFFFF);
                    if (!there) wrongFiles += file + " ";
                }
            for (uint32_t i = 0; i < count && i < 5; i++) last[now[i].name] = now[i].index;
            if (all != steps[step].registered || !wrongFiles.empty() || count != want) {
                printf("session load %d: %s(%s wanted), %u files listed (%zu wanted), wrong: %s\n", step + 1, all.c_str(), steps[step].registered.c_str(), count, want, wrongFiles.c_str());
                listOk = false;
            }
        }
    }
    const bool firstOk = !stream || firstPass == std::string("raw:prop_a arc:prop_b arc:tex_c raw!prop_ver arc:prop_ver arc:prop_res raw!late_d arc!late_d ") +
                                                     (startup ? "raw:prop_twice raw!prop_wrong raw:prop_new " : "");
    char rl[16] = "", rv[16] = "";
    if (rescan) {
        put(late, "LATE");
        DeleteFileW(looseFiles[0].path.c_str());
        for (int i = 0; i < 100 && (strcmp(rl, "LATE") || strcmp(rv, "LOOSE-B")); i++) {
            Sleep(100);
            readV("common:/data/late.txt", true, rl);
            readV("common:/data/version.txt", true, rv);
        }
    }
    ntRead(open(L"common.rpf"));
    // a handle reopened from the rebuilt file's (larp's DirectStorage reads that way): its read is logged too
    {
        HANDLE h = open(L"common.rpf");
        HANDLE r = ReOpenFile(h, GENERIC_READ, FILE_SHARE_READ, 0);
        char b[4]; DWORD n = 0; OVERLAPPED ov{}; ov.Offset = 2;
        ReadFile(r, b, 3, &n, &ov);
        CloseHandle(r); CloseHandle(h);
    }
    // full host paths (C:\...\game\common.rpf, \\?\C:\...\game\...): the loader knows the game folder from the original executable
    std::string ha, hs, hp;
    if (exe) {
        ha = first(open((gameDir + sep + L"common.rpf").c_str()));
        hs = first(open((L"\\\\?\\" + gameDir + sep + store).c_str()));
        hp = first(open((gameDir + sep + L"pack" + sep + L"p" + sep + store).c_str()));
    }
    // attributes, asked as the game does before it opens an archive: a rebuilt or an added file's are the mods folder's,
    // everything else's (a folder too, and one only the mods folder has) are what Windows says, with its last error
    std::wstring log = dir + sep + L"vicerpf_mods.log";
    auto ask = reinterpret_cast<AttributesOf>(GetProcAddress(game, "attributesOf"));
    const std::wstring mods = dir + sep + L"rpf" + sep;
    const int openLines = logLines(log, "open "), modLines = logLines(log, "  -> ");
    std::string wrong;
    sameAttributes(ask, added, mods + added, true, wrong);
    sameAttributes(ask, drive + added, mods + added, true, wrong);
    sameAttributes(ask, L"common.rpf", mods + L"common.rpf", true, wrong);
    sameAttributes(ask, L"." + sep + store, mods + store, true, wrong);
    if (exe) {
        sameAttributes(ask, gameDir + sep + added, mods + added, true, wrong);
        sameAttributes(ask, L"\\\\?\\" + gameDir + sep + L"common.rpf", mods + L"common.rpf", true, wrong);
    }
    sameAttributes(ask, L"third.rpf", looseArchive ? looseFiles[3].path : gameDir + sep + L"third.rpf", true, wrong);
    sameAttributes(ask, L"other.rpf", gameDir + sep + L"other.rpf", true, wrong);
    sameAttributes(ask, L"gone.rpf", gameDir + sep + L"gone.rpf", true, wrong);
    sameAttributes(ask, L"pack", gameDir + sep + L"pack", true, wrong);
    sameAttributes(ask, L"added", gameDir + sep + L"added", false, wrong);
    sameAttributes(ask, addedGone, gameDir + sep + addedGone, false, wrong);
    sameAttributes(ask, L"missing.rpf", gameDir + sep + L"missing.rpf", false, wrong);
    sameAttributes(ask, L"no" + sep + L"missing.rpf", gameDir + sep + L"no" + sep + L"missing.rpf", false, wrong);
    // none of it is logged as an open or counts toward the 400 that are: more calls than that, then an open still logs
    Attributes one;
    for (int i = 0; i < 250; i++) ask(L"common.rpf", &one);
    const bool quiet = logLines(log, "open ") == openLines && logLines(log, "  -> ") == modLines;
    const std::string an = first(open(added.c_str()));
    const bool attributesOk = wrong.empty() && quiet && an == "ADDED" && logLines(log, "open ") == openLines + 1;
    bool hostOk = !exe || (ha == "MOD" && hs == "STORE" && hp == "PACKSTORE");
    // the read log: each ReadFile of the rebuilt common.rpf once (not again for the NtReadFile under it), the NtReadFile read too
    int whole = logLines(log, "common.rpf 0x0 +0xF"), straight = logLines(log, "common.rpf 0x1 +0x2"), reopened = logLines(log, "common.rpf 0x2 +0x3");
    bool readsOk = whole == (exe ? 3 : 2) && straight == 1 && reopened == 1;
    using Sig = const unsigned char* (*)();
    const unsigned char* sig = reinterpret_cast<Sig>(GetProcAddress(game, "sigSwitch"))();
    bool patched = sig[5] == 0x30 && sig[6] == 0xD2 && sig[7] == 0x90;  // sete dl -> xor dl,dl; nop
    bool looseOk;
    if (loose[0]) {
        looseOk = strcmp(lv, "LOOSE-A") == 0 && strcmp(lc, "LOOSE-A") == 0 && strcmp(lp, "LOOSE-P") == 0 && strcmp(lm, "ARCHIVE") == 0 &&
                  strcmp(lw, "ARCHIVE") == 0 && strcmp(lu, "ARCHIVE") == 0 && third == (looseArchive ? "LOOSEARCH" : "ORIG3") &&
                  logLines(log, "has it too; the first mod's is used") >= 1 && logLines(log, "loose common:/data/version.txt -> ") >= 1 &&
                  (!rescan || (strcmp(rl, "LATE") == 0 && strcmp(rv, "LOOSE-B") == 0 && logLines(log, "loose (rescanned):") >= 1));
    } else {
        looseOk = strcmp(lv, "ARCHIVE") == 0 && third == "ORIG3";
    }
    looseOk = looseOk && logLines(log, "third.rpf: not used: it is empty") == 1 &&
              logLines(log, "zero.rpf: not used: it starts with zeros") == (looseArchive ? 1 : 0) &&
              logLines(log, "pack.rpf: an archive the game mounts through a changeset") == (looseArchive ? 1 : 0);
    looseOk = looseOk && registered == wantRegistered && firstOk &&
              (!stream || (logLines(log, "prop_long.zdr: not used: path too long") == 1 &&
                           logLines(log, "replaces the game's (archive handle 00010000)") == 1 && logLines(log, "prop_new.zdr: added") == (startup ? 4 : 1) &&
                           logLines(log, "prop_twice.zdr: added") == (startup ? 2 : 1) &&
                           logLines(log, "prop_twice.zdr: the game has a file of this name too") == (startup ? 2 : 1) &&
                           logLines(log, "an earlier mod has a file of that name") == 1 &&
                           logLines(log, "prop_bad.zdr: not used: its RSC8 header says") == 1 &&
                           logLines(log, "prop_empty.zdr: not used: it is empty") == 1 &&
                           logLines(log, "prop_ver.zdr: not used: the game refused it") == 1 && logLines(log, "prop_ver.zdr: replaces") == 0 &&
                           logLines(log, "prop_res.zdr: not used: the game's file of that name is a resource") == 1 &&
                           logLines(log, "prop_wrong.zdr: not added: the game refused it") == 1 && logLines(log, "prop_wrong.zdr: added") == 0 &&
                           logLines(log, "late_d.zld: replaces the game's") == 1));
    // the entry point's bytes as the file has them, and the start-up behind it hooked instead
    bool entryOk = entryKept(game, image) && logLines(log, "left as it is; the start-up it goes on to, at ") == 1;
    bool ok = entryOk && a == "MOD" && d == "MOD" && b == "OTHER" && s == "STORE" && p == "PACKSTORE" && g == "GAMEGONE" && patched == wantOff && hostOk && readsOk && looseOk && listOk && attributesOk;
    printf("%s: common.rpf read %s (with a drive %s), other.rpf read %s, the store read %s, the pack's store of that name read %s, a rebuilt file removed after load read %s, signature check %s",
           ok ? "PASS" : "FAIL", a.c_str(), d.c_str(), b.c_str(), s.c_str(), p.c_str(), g.c_str(), patched ? "off" : "on");
    if (exe) printf("; by full path: common.rpf read %s, the store (\\\\?\\) read %s, the pack's store read %s", ha.c_str(), hs.c_str(), hp.c_str());
    printf("; reads logged: %d whole (ReadFile), %d by NtReadFile, %d through a reopened handle", whole, straight, reopened);
    printf("; loose (%S): common:/data/version.txt read %s, in other case %s, platform:/ %s, a file no mod has %s, a write %s, update:/ %s, third.rpf %s",
           loose[0] ? loose : L"none", lv, lc, lp, lm, lw, lu, third.c_str());
    if (rescan) printf("; after a rescan: a new file read %s, a removed one read %s", rl, rv);
    printf("; streaming registered: %s; vicerpf_stream_files %s: %s", registered.c_str(), listOk ? "right" : "WRONG", listed.c_str());
    printf("; an added archive read %s, attributes %s%s, asking for them %s", an.c_str(), wrong.empty() ? "right" : "WRONG", wrong.c_str(),
           quiet ? "logged nothing" : "LOGGED an open");
    printf("; the entry point's bytes %s", entryOk ? "kept" : "CHANGED (or the start-up not hooked)");
    printf("\n");
    return ok ? 0 : 1;
}

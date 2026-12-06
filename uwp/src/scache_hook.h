// The console driver's shader-compile store, and the hooks that keep it working.
//
// The D3D12 pipeline-cache APIs (CreatePipelineLibrary, GetCachedBlob) remove the device on this console, so
// the only usable cache is the driver's own, one layer below them: its user-mode DLL resolves nine
// ShaderCache_* exports from **scache.dll** (loaded at run time with LoadLibraryW) and looks a shader up
// before compiling it:
//
//     ShaderCache_FindLocalValue -> ShaderCache_FindRemoteValue -> [the compile] ->
//     ShaderCache_ComputeLocalHashKey -> ShaderCache_AddLocalValue -> ShaderCache_AddRemoteValue
//
// A failure here is silent: if the provider will not load, or its Create fails, the driver latches "cache off"
// and never calls any of the nine again -- no log, no error, no HRESULT.
//
// The provider's Create takes a descriptor whose size fields are zero and substitutes small defaults: a 1 MiB
// arena, 128 in-memory entries, a 64 KiB / 16-entry tier and a 16 MiB value file, which holds a few hundred
// shaders. The title has thousands, so the store evicts and every launch recompiles. The offsets below are the
// provider's own prologue defaults:
//
//     +0x00 alloc fn     +0x08 free fn    +0x10 flags      +0x14 const
//     +0x18 store name L"SCacheS"         +0x20            +0x24
//     +0x28 bytes (0 -> 1 MiB)            +0x2c entries (0 -> 128)
//     +0x30 bytes (0 -> 64 KiB)           +0x34 entries (0 -> 16)
//     +0x38 bytes (0 -> 16 MiB)
//
// scache.dll builds "<app container folder>\SCacheS.{idx,val,lock}" from one imported function,
// GetAppContainerFolderPath, and frees the result with CoTaskMemFree; replacing that IAT entry moves the store.
// That matters because the volume behind \AC is 3.0 GB shared by every package on the console, and a store
// that cannot be created there leaves the cache silently absent.
//
// DES_SCACHE selects the mode and E:\Soulbrandt\scache.ini overrides it: 0 off, 1 census (+ export dump),
// 2 resize the descriptor, 3 also keep the store on E: (the mode this build ships), 4 load the provider and
// touch nothing, 5 also count Create, 6 the full fix (store on E: and Create resized). "mult=" scales the five
// size fields (default 64: a 1 GiB value file, 8,192 entries). Every store call is fault-guarded: the first
// fault turns the cache off for the run (a miss is always correct, the driver compiles), writes a marker, and
// the next launch moves the abandoned store aside as *.bad.
namespace scache {

// Eight arguments, not five: on x64 the first four arrive in registers and the rest on the stack, so a thunk
// declaring fewer parameters drops the callee's stack arguments. Extra ones are harmless.
typedef uintptr_t(WINAPI* ScFn)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                               uintptr_t);

enum { kCreate, kDestroy, kHash, kFindLocal, kAddLocal, kFree, kFindRemote, kAddRemote, kFlush, kScN };
static char const* const kName[kScN] = {
    "ShaderCache_Create",          "ShaderCache_Destroy",        "ShaderCache_ComputeLocalHashKey",
    "ShaderCache_FindLocalValue",  "ShaderCache_AddLocalValue",  "ShaderCache_FreeValue",
    "ShaderCache_FindRemoteValue", "ShaderCache_AddRemoteValue", "ShaderCache_Flush"};

static ScFn g_real[kScN];
static volatile LONG g_calls[kScN];
static volatile LONG g_nz[kScN];    /* Find* returns nonzero on a HIT: this is the hit rate */
static volatile LONG g_poison;
static int g_mode;
static unsigned g_mult = 64;
/* Set only for the mode that resizes, and honoured only once the descriptor is confirmed to be the provider's
 * own (LooksLikeProviderDesc). */
static bool g_resizeOk;
static std::wstring g_store;
static HMODULE g_prov;

/* This file opens its log files directly instead of going through main.cpp's Log: that one calls
 * ApplicationData::Current(), and a hook doing so on the driver's load or compile path can block on the
 * application-model broker while the loader lock is held. The path is captured before any hook exists. */
static std::wstring g_logW;

static void LogS(wchar_t const* msg) {
    OutputDebugStringW(msg);
    OutputDebugStringW(L"\n");
    FILE* f = nullptr;
    if (!g_logW.empty() && _wfopen_s(&f, g_logW.c_str(), L"a") == 0 && f) {
        fwprintf(f, L"%ls\n", msg);
        fflush(f);
        fclose(f);
    }
    if (_wfopen_s(&f, L"E:\\soulbrandt-stage.log", L"a") == 0 && f) {
        fwprintf(f, L"%ls\n", msg);
        fflush(f);
        fclose(f);
    }
}

static void LogLine(wchar_t const* fmt, ...) {
    wchar_t line[512] = {0};
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(line, 512, _TRUNCATE, fmt, ap);
    va_end(ap);
    LogS(line);
}

/* ---- the store the driver asks for ---------------------------------------------------------------- */

struct DescCopy {
    unsigned char b[0x40];
};
static DescCopy s_desc;   /* Create happens once, inside device creation */

// Isolated so /EHsc accepts __try: no C++ unwind objects may live in this frame.
static bool CopyDesc(void const* src, void* dst) {
    __try {
        memcpy(dst, src, 0x40);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

struct Field {
    unsigned off;
    unsigned dflt;
};
static Field const kFields[] = {
    {0x28, 0x100000}, {0x2c, 0x80}, {0x30, 0x10000}, {0x34, 0x10}, {0x38, 0x1000000}};

static void ResizeDesc(unsigned char* b, unsigned mult) {
    for (Field const& f : kFields) {
        unsigned cur = 0;
        memcpy(&cur, b + f.off, 4);
        const unsigned long long base = cur ? cur : f.dflt;   /* zero means "use your defaults" */
        unsigned long long out = base * mult;
        if (out > 0xF0000000ull) out = 0xF0000000ull;          /* the field is a DWORD */
        const unsigned w = (unsigned)out;
        memcpy(b + f.off, &w, 4);
    }
}

/* Only the provider's own descriptor may be resized: D3DSCache.dll forwards into this provider with a
 * different struct, and writing the size fields into one of those removes the device. The provider's struct
 * names its store at +0x18, so that pointer is the test; anything else is forwarded untouched. */
static bool LooksLikeProviderDesc(unsigned char const* b) {
    uintptr_t name = 0;
    memcpy(&name, b + 0x18, 8);
    if (!name) return false;
    bool ok = false;
    __try {
        wchar_t const* p = (wchar_t const*)name;
        ok = p[0] == L'S' && p[1] == L'C' && p[2] == L'a' && p[3] == L'c' && p[4] == L'h' && p[5] == L'e' &&
             p[6] == L'S' && p[7] == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    return ok;
}

static unsigned DescField(unsigned char const* b, unsigned off) {
    unsigned v = 0;
    memcpy(&v, b + off, 4);
    return v;
}

static void LogGeometry(unsigned char const* b, unsigned mult) {
    LogLine(L"[scache] store geometry x%u: %u/%u, %u/%u, value %u bytes", mult, DescField(b, 0x28),
            DescField(b, 0x2c), DescField(b, 0x30), DescField(b, 0x34), DescField(b, 0x38));
}

static void Quarantine() {
    if (g_store.empty()) return;
    std::wstring marker = g_store + L"\\scache_bad.txt";
    if (GetFileAttributesW(marker.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    static wchar_t const* const ext[] = {L".idx", L".val", L".lock"};
    int moved = 0;
    for (wchar_t const* e : ext) {
        std::wstring from = g_store + L"\\SCacheS" + e;
        std::wstring to = from + L".bad";
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) ++moved;
    }
    DeleteFileW(marker.c_str());
    LogLine(L"[scache] last run faulted inside the store: moved %d file(s) aside as *.bad", moved);
}

static void Poison(int i) {
    if (InterlockedExchange(&g_poison, 1) != 0) return;
    LogLine(L"[scache] FAULT in %hs: the driver's cache is OFF for this run (a miss is always correct)",
            kName[i]);
    if (!g_store.empty()) {
        _wmkdir(L"E:\\Soulbrandt");
        _wmkdir(g_store.c_str());
        std::wstring marker = g_store + L"\\scache_bad.txt";
        FILE* f = _wfopen(marker.c_str(), L"wb");
        if (f) {
            fwrite(kName[i], 1, strlen(kName[i]), f);
            fclose(f);
        }
    }
}

/* ---- the nine calls ------------------------------------------------------------------------------ */

static uintptr_t Dispatch(int i, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e,
                          uintptr_t f, uintptr_t g, uintptr_t h) {
    const LONG n = InterlockedIncrement(&g_calls[i]);
    ScFn const real = g_real[i];
    if (!real) return 0;
    const uintptr_t orig = a;
    bool resized = false;
    if (i == kCreate && n <= 4 && a) {
        unsigned char raw[64] = {0};
        if (CopyDesc((void const*)a, raw)) {
            wchar_t line[512] = {0};
            int k = swprintf_s(line, L"[scache] Create #%ld descriptor:", (long)n);
            for (int j = 0; j < 64 && k > 0; j += 4) {
                unsigned v = 0;
                memcpy(&v, raw + j, 4);
                k += swprintf_s(line + k, 512 - (size_t)k, L" %02x:%08x", j, v);
            }
            LogS(line);
        }
    }
    if (i == kCreate && n == 1 && g_mode >= 2 && g_resizeOk && g_mult > 1 && a) {
        if (CopyDesc((void const*)a, s_desc.b)) {
            if (LooksLikeProviderDesc(s_desc.b)) {
                ResizeDesc(s_desc.b, g_mult);
                a = (uintptr_t)s_desc.b;
                resized = true;
                LogGeometry(s_desc.b, g_mult);
            } else {
                LogS(L"[scache] Create received a descriptor that is not the provider's own; forwarded "
                     L"unchanged");
            }
        } else {
            LogS(L"[scache] the Create descriptor is unreadable; forwarding the driver's own");
        }
    }
    uintptr_t r = 0;
    __try { r = real(a, b, c, d, e, f, g, h); } __except (EXCEPTION_EXECUTE_HANDLER) {
        Poison(i);
        return 0;
    }
    if (i == kCreate && resized && (long)r < 0) {
        // The resized store was refused: the driver's own descriptor beats having no cache at all.
        LogLine(L"[scache] Create refused the resized store (0x%08x); retrying with the driver's own",
                (unsigned)r);
        __try { r = real(orig, b, c, d, e, f, g, h); } __except (EXCEPTION_EXECUTE_HANDLER) {
            Poison(i);
            return 0;
        }
        LogLine(L"[scache] Create fallback -> 0x%08x", (unsigned)r);
    }
    if (r) InterlockedIncrement(&g_nz[i]);
    if (n <= 4 || (n & 2047) == 0) {
        LogLine(L"[scache] %hs #%ld a=0x%llx b=0x%llx c=0x%llx d=0x%llx e=0x%llx -> 0x%llx", kName[i], (long)n,
                (unsigned long long)a, (unsigned long long)b, (unsigned long long)c, (unsigned long long)d,
                (unsigned long long)e, (unsigned long long)r);
    }
    return r;
}

#define SC_THUNK(ix)                                                                                       \
    static uintptr_t WINAPI Thunk##ix(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e,      \
                                      uintptr_t f, uintptr_t g, uintptr_t h) {                             \
        return Dispatch(ix, a, b, c, d, e, f, g, h);                                                       \
    }
SC_THUNK(0) SC_THUNK(1) SC_THUNK(2) SC_THUNK(3) SC_THUNK(4) SC_THUNK(5) SC_THUNK(6) SC_THUNK(7) SC_THUNK(8)
#undef SC_THUNK

static void* const kThunk[kScN] = {(void*)&Thunk0, (void*)&Thunk1, (void*)&Thunk2, (void*)&Thunk3,
                                   (void*)&Thunk4, (void*)&Thunk5, (void*)&Thunk6, (void*)&Thunk7,
                                   (void*)&Thunk8};

/* ---- where the store lives ----------------------------------------------------------------------- */

// Replaces the one import scache.dll builds its store path from, which is how the store leaves the shared
// 3.0 GB \AC volume. CoTaskMemAlloc: the caller frees the result with CoTaskMemFree.
static HRESULT WINAPI HookAcfp(LPCWSTR, LPWSTR* out) {
    if (!out) return E_INVALIDARG;
    const size_t n = g_store.size() + 1;
    LPWSTR p = (LPWSTR)CoTaskMemAlloc(n * sizeof(wchar_t));
    if (!p) return E_OUTOFMEMORY;
    memcpy(p, g_store.c_str(), n * sizeof(wchar_t));
    *out = p;
    return S_OK;
}

/* ---- putting the thunks in front of the driver --------------------------------------------------- */

/* An export is a 32-bit RVA the loader adds to the module base, so a thunk in another module is reachable
 * only while the distance fits in 32 bits. The host and scache.dll are far apart, so this allocates a page
 * inside the provider's own window and fills it with six-byte relays, each of which jumps anywhere. The
 * loader-import hooks below are the primary mechanism; this covers a driver that reads the export table. */
static void* RelayPage(HMODULE m) {
    static void* page;
    if (page) return page;
    const uintptr_t base = (uintptr_t)m;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    int scanned = 0, freeSeen = 0;
    MEMORY_BASIC_INFORMATION mbi;
    uintptr_t a = (base + gran - 1) & ~(gran - 1);
    while (a < base + 0x7fff0000ull) {   /* the whole window an unsigned RVA can reach */
        if (!VirtualQuery((void*)a, &mbi, sizeof mbi)) break;
        ++scanned;
        if (mbi.State == MEM_FREE && mbi.RegionSize >= gran) {
            ++freeSeen;
            void* const want = (void*)(((uintptr_t)mbi.BaseAddress + gran - 1) & ~(gran - 1));
            /* READWRITE, not EXECUTE_READWRITE: the container refuses an RWX page. Each slot is flipped to
             * RX as it is written (RelayFor). */
            void* p = VirtualAlloc(want, gran, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (p && (uintptr_t)p >= base && (uintptr_t)p - base <= 0x7fffffffull) {
                LogLine(L"[scache] relay page at 0x%p, 0x%llx above the provider (scan %d, free %d)", p,
                        (unsigned long long)((uintptr_t)p - base), scanned, freeSeen);
                page = p;
                return p;
            }
            if (p) VirtualFree(p, 0, MEM_RELEASE);
        }
        if (!mbi.RegionSize) break;
        a = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    }
    static LONG said = 0;
    if (InterlockedCompareExchange(&said, 1, 0) == 0) {
        LogLine(L"[scache] no free page within 2 GB above the provider (scan %d, free %d); the export "
                L"table stays as it is", scanned, freeSeen);
    }
    return nullptr;
}

/* mov rax, imm64 ; jmp rax -- preserves every register, flag and stack argument the caller set up. */
static void* RelayFor(HMODULE m, void* target) {
    static unsigned used;
    void* const page = RelayPage(m);
    if (!page || used >= 4000u) return nullptr;
    unsigned char* const slot = (unsigned char*)page + (size_t)used * 16u;
    slot[0] = 0x48;
    slot[1] = 0xB8;
    const uint64_t t = (uint64_t)(uintptr_t)target;
    memcpy(slot + 2, &t, 8);
    slot[10] = 0xFF;
    slot[11] = 0xE0;
    DWORD old = 0;
    VirtualProtect(slot, 16, PAGE_EXECUTE_READ, &old);   /* the page was allocated RW; code is RX here */
    FlushInstructionCache(GetCurrentProcess(), slot, 16);
    ++used;
    return slot;
}

static bool PatchExport(HMODULE m, char const* name, void* fn) {
    auto base = (unsigned char*)m;
    auto dos = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto nt = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    const IMAGE_DATA_DIRECTORY& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dd.VirtualAddress) return false;
    auto dir = (IMAGE_EXPORT_DIRECTORY*)(base + dd.VirtualAddress);
    auto names = (DWORD*)(base + dir->AddressOfNames);
    auto ords = (WORD*)(base + dir->AddressOfNameOrdinals);
    auto funcs = (DWORD*)(base + dir->AddressOfFunctions);
    for (DWORD i = 0; i < dir->NumberOfNames; ++i) {
        if (strcmp((char const*)(base + names[i]), name)) continue;
        DWORD* slot = &funcs[ords[i]];
        uintptr_t target = (uintptr_t)fn;
        long long delta = (long long)(target - (uintptr_t)base);
        if (delta <= 0 || delta > 0x7fffffffll) {
            void* const relay = RelayFor(m, fn);
            if (!relay) return false;
            target = (uintptr_t)relay;
            delta = (long long)(target - (uintptr_t)base);
        }
        if (delta <= 0 || delta > 0x7fffffffll) return false;
        DWORD old = 0;
        if (!VirtualProtect(slot, sizeof(DWORD), PAGE_READWRITE, &old)) return false;
        *slot = (DWORD)delta;
        VirtualProtect(slot, sizeof(DWORD), old, &old);
        FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
        return (void*)(base + *slot) == (void*)target;
    }
    return false;
}

// One import table entry, addressed by RVA to its IAT and to its name table.
static bool PatchOne(unsigned char* base, DWORD iatRva, DWORD intRva, char const* name, void* fn) {
    if (!iatRva || !intRva) return false;
    auto iat = (IMAGE_THUNK_DATA64*)(base + iatRva);
    auto names = (IMAGE_THUNK_DATA64*)(base + intRva);
    for (; names->u1.AddressOfData; ++names, ++iat) {
        if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)) continue;
        if ((names->u1.AddressOfData >> 63) != 0) continue;
        auto byname = (IMAGE_IMPORT_BY_NAME*)(base + (DWORD)names->u1.AddressOfData);
        if (strcmp((char const*)byname->Name, name)) continue;
        DWORD old = 0;
        if (!VirtualProtect(&iat->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) return false;
        iat->u1.Function = (ULONGLONG)(uintptr_t)fn;
        VirtualProtect(&iat->u1.Function, sizeof(void*), old, &old);
        return true;
    }
    return false;
}

/* Both of a module's import tables. The delay table matters: a delay-loaded import is resolved by the delay
 * helper at its first call, so patching only the regular table leaves the driver calling the real one. */
static bool PatchImport(HMODULE m, char const* name, void* fn) {
    auto base = (unsigned char*)m;
    auto dos = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto nt = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    bool patched = false;
    const IMAGE_DATA_DIRECTORY& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dd.VirtualAddress) {
        auto imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dd.VirtualAddress);
        for (; imp->Name; ++imp) {
            const DWORD intRva = imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk;
            if (PatchOne(base, imp->FirstThunk, intRva, name, fn)) patched = true;
        }
    }
    const IMAGE_DATA_DIRECTORY& dl = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    if (dl.VirtualAddress) {
        auto d = (IMAGE_DELAYLOAD_DESCRIPTOR*)(base + dl.VirtualAddress);
        for (int i = 0; i < 64 && d->DllNameRVA; ++i, ++d) {
            const DWORD iatRva = d->ImportAddressTableRVA;
            const DWORD intRva = d->ImportNameTableRVA ? d->ImportNameTableRVA : d->ImportAddressTableRVA;
            if (PatchOne(base, iatRva, intRva, name, fn)) patched = true;
        }
    }
    return patched;
}

static void Redirect(HMODULE h) {
    if (!(g_mode == 3 || g_mode >= 6)) return;
    _wmkdir(L"E:\\Soulbrandt");
    _wmkdir(g_store.c_str());
    if (GetFileAttributesW(g_store.c_str()) == INVALID_FILE_ATTRIBUTES) {
        LogS(L"[scache] the store folder could not be made; the store stays in the \\AC folder");
        return;
    }
    Quarantine();
    if (PatchImport(h, "GetAppContainerFolderPath", (void*)&HookAcfp)) {
        LogLine(L"[scache] store redirected to %ls", g_store.c_str());
    } else {
        LogS(L"[scache] scache.dll does not import GetAppContainerFolderPath; the redirect is VOID");
    }
}

// Every export the provider has, so a driver resolving a differently named entry point is visible in the log.
static void DumpExports(HMODULE m) {
    auto base = (unsigned char*)m;
    __try {
        auto dos = (IMAGE_DOS_HEADER*)base;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
        auto nt = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
        const IMAGE_DATA_DIRECTORY& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
        if (!dd.VirtualAddress) return;
        auto dir = (IMAGE_EXPORT_DIRECTORY*)(base + dd.VirtualAddress);
        auto names = (DWORD*)(base + dir->AddressOfNames);
        for (DWORD i = 0; i < dir->NumberOfNames && i < 40; ++i) {
            const char* nm = (char const*)(base + names[i]);
            std::wstring w(nm, nm + strlen(nm));
            LogLine(L"[scache] provider exports %ls", w.c_str());
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { LogS(L"[scache] export walk faulted"); }
}

// Called with the provider's module handle however it arrived: the real entry points are captured before the
// export table changes, or GetProcAddress would hand back our thunk.
static void Adopt(HMODULE h, wchar_t const* why) {
    if (!h) return;
    if (!g_prov) g_prov = h;
    wchar_t path[MAX_PATH] = {0};
    GetModuleFileNameW(h, path, MAX_PATH);
    int have = 0, patched = 0;
    for (int i = 0; i < kScN; ++i) {
        void* const real = (void*)GetProcAddress(h, kName[i]);
        if (!real) continue;
        ++have;
        g_real[i] = (ScFn)real;
    }
    /* Create only, never modified: D3DSCache.dll forwards into this provider, so these thunks sit on
     * D3D12Core's own path too, where a wrong forward removes the device. */
    if (g_real[kCreate] && PatchExport(h, kName[kCreate], kThunk[kCreate])) ++patched;
    LogLine(L"[scache] provider %ls at 0x%p (%ls): %d of nine exports, Create %ls", path, (void*)h, why, have,
            patched ? L"counted (never modified)" : L"not patched");
    Redirect(h);
    if (g_mode == 1) DumpExports(h);
    if (patched < have) {
        LogS(L"[scache] the rest rely on the driver's GetProcAddress hook below");
    }
}

/* ---- the driver resolves the nine once, inside device creation -------------------------------------
 * It also loads the provider itself, so the module it ends up with may not be the one patched through the
 * export table. Hooking its IAT for LoadLibraryW/LoadLibraryExW/GetProcAddress covers that: whatever it loads
 * is adopted, and the entry points it asks for are answered with our thunks. */
static HMODULE(WINAPI* g_llw)(LPCWSTR);
static FARPROC(WINAPI* g_gpa)(HMODULE, LPCSTR);

static bool NameIs(LPCWSTR w, char const* a) {
    if (!w || !a) return false;
    for (;; ++w, ++a) {
        wchar_t lw = (*w >= L'A' && *w <= L'Z') ? (wchar_t)(*w + 32) : *w;
        char la = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        if (lw != (wchar_t)(unsigned char)la) return false;
        if (!lw) return true;
    }
}

// A suffix test: a load may name the file by full path, and an exact compare would then miss it.
static bool ProviderName(LPCWSTR w) {
    if (!w) return false;
    const size_t wl = wcslen(w);
    for (char const* a : {"scache.dll", "scache_lnm.dll"}) {
        const size_t al = strlen(a);
        if (wl >= al && NameIs(w + (wl - al), a)) return true;
    }
    return false;
}

static LONG g_llwSeen, g_gpaSeen;

static HMODULE WINAPI HookLlw(LPCWSTR name) {
    HMODULE h = g_llw ? g_llw(name) : LoadLibraryW(name);
    if (name && InterlockedIncrement(&g_llwSeen) <= 16) LogLine(L"[scache] driver loads %ls -> 0x%p", name, (void*)h);
    if (h && ProviderName(name)) {
        LogS(L"[scache] that is the provider; adopting it");
        Adopt(h, L"driver load");
    }
    return h;
}

static HMODULE(WINAPI* g_llex)(LPCWSTR, HANDLE, DWORD);

static HMODULE WINAPI HookLlex(LPCWSTR name, HANDLE file, DWORD flags) {
    HMODULE h = g_llex ? g_llex(name, file, flags) : LoadLibraryExW(name, file, flags);
    if (name && InterlockedIncrement(&g_llwSeen) <= 16)
        LogLine(L"[scache] driver loads (ex) %ls -> 0x%p", name, (void*)h);
    if (h && ProviderName(name)) {
        LogS(L"[scache] that is the provider; adopting it (ex)");
        Adopt(h, L"driver load ex");
    }
    return h;
}

// By name, whatever handle it names: the nine names belong to this cache alone, so the name is a safe test.
static FARPROC WINAPI HookGpa(HMODULE h, LPCSTR fn) {
    FARPROC p = g_gpa ? g_gpa(h, fn) : GetProcAddress(h, fn);
    if (!fn || (uintptr_t)fn <= 0xffff) return p;
    for (int i = 0; i < kScN; ++i) {
        if (strcmp(fn, kName[i])) continue;
        if (h && h != g_prov) Adopt(h, L"resolved by the driver");
        if (!p) {
            LogLine(L"[scache] %hs is not in that module; the driver will latch its cache off", fn);
            break;
        }
        g_real[i] = (ScFn)p;
        if (InterlockedIncrement(&g_gpaSeen) <= 12) LogLine(L"[scache] intercept %hs", fn);
        return (FARPROC)kThunk[i];
    }
    return p;
}

static volatile LONG g_umdHooked;

/* Both loader imports, patched on the driver's own IAT: the driver loads its provider and resolves all nine
 * exports through them, so this is in front of the cache with no RVA arithmetic and no relay page. */
static bool HookUmd() {
    static wchar_t const* const names[] = {L"umd12ddi_arden.dll", L"umd12ddi.dll"};
    bool found = false;
    for (wchar_t const* n : names) {
        HMODULE u = GetModuleHandleW(n);
        if (!u) continue;
        found = true;
        if (!g_llw) {
            FARPROC p = GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "LoadLibraryW");
            if (p && PatchImport(u, "LoadLibraryW", (void*)&HookLlw)) {
                g_llw = (HMODULE(WINAPI*)(LPCWSTR))p;
                LogLine(L"[scache] %ls: LoadLibraryW hooked", n);
                g_umdHooked = 1;
            } else {
                LogLine(L"[scache] %ls: LoadLibraryW NOT hooked (import %ls)", n,
                        p ? L"not found in its table" : L"unresolvable");
            }
        }
        if (!g_gpa) {
            FARPROC p = GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "GetProcAddress");
            if (p && PatchImport(u, "GetProcAddress", (void*)&HookGpa)) {
                g_gpa = (FARPROC(WINAPI*)(HMODULE, LPCSTR))p;
                LogLine(L"[scache] %ls: GetProcAddress hooked", n);
                g_umdHooked = 1;
            } else {
                LogLine(L"[scache] %ls: GetProcAddress NOT hooked (import %ls)", n,
                        p ? L"not found in its table" : L"unresolvable");
            }
        }
        if (!g_llex) {
            FARPROC p = GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "LoadLibraryExW");
            if (p && PatchImport(u, "LoadLibraryExW", (void*)&HookLlex)) {
                g_llex = (HMODULE(WINAPI*)(LPCWSTR, HANDLE, DWORD))p;
                LogLine(L"[scache] %ls: LoadLibraryExW hooked", n);
            } else {
                LogLine(L"[scache] %ls: LoadLibraryExW not in its table", n);
            }
        }
    }
    return found && g_llw && g_gpa;
}

/* The driver appears during D3D12CreateDevice and resolves inside that same call, so polling is only the
 * fallback for a driver that will not load by name. */
static void UmdWatch() {
    for (int i = 0; i < 480; ++i) {
        if (HookUmd()) {
            Log(L"[scache] the driver appeared later; the hook is in place, but its resolve may already have run");
            return;
        }
        Sleep(250);
    }
    LogS(L"[scache] the driver DLL never appeared; this run measures nothing");
}

/* ---- which driver and which provider are really in this process ---------------------------------- */

// Toolhelp is desktop-partition only, so the module list comes from the PEB, which every process has.
struct LdrEntryT {
    LIST_ENTRY InLoadOrderLinks;
    LIST_ENTRY InMemoryOrderLinks;
    LIST_ENTRY InInitializationOrderLinks;
    void* dllBase;
    void* entryPoint;
    unsigned long sizeOfImage;
    struct {
        unsigned short length, maxLength;
        wchar_t* buffer;
    } fullName, baseName;
};
struct PebT {
    unsigned char pad[0x18];
    void* ldr;
};
struct LdrT {
    unsigned long length;
    unsigned long initialized;
    void* ssHandle;
    LIST_ENTRY inLoadOrder;
    LIST_ENTRY inMemoryOrder;
    LIST_ENTRY inInitOrder;
};

/* Lists the modules that matter here with their full paths: ntdll dedups by resolved path, so a DriverStore
 * copy and a System32 copy are two different modules, and which one is loaded decides whether a hook can see
 * the driver's load at all. */
static void ModScan(wchar_t const* why, bool everything) {
    auto peb = (PebT*)__readgsqword(0x60);
    if (!peb || !peb->ldr) return;
    auto head = &((LdrT*)peb->ldr)->inMemoryOrder;
    int n = 0;
    for (auto p = head->Flink; p != head && n < 500; p = p->Flink) {
        auto e = (LdrEntryT*)((char*)p - 0x10);
        if (!e->baseName.buffer) continue;
        ++n;
        std::wstring name(e->baseName.buffer, e->baseName.length / sizeof(wchar_t));
        std::wstring lower = name;
        for (auto& c : lower) c = (wchar_t)towlower(c);
        const bool interesting = lower.find(L"umd12ddi") != std::wstring::npos ||
                                 lower.find(L"scache") != std::wstring::npos ||
                                 lower.find(L"kmd") != std::wstring::npos ||
                                 lower == L"d3d12.dll" || lower == L"d3d12core.dll";
        if (!interesting && !everything) continue;
        std::wstring path(e->fullName.buffer ? e->fullName.buffer : L"?",
                          e->fullName.buffer ? e->fullName.length / sizeof(wchar_t) : 1);
        LogLine(L"[mods] %ls %ls base 0x%p size %lu", why, path.c_str(), e->dllBase,
                (unsigned long)e->sizeOfImage);
    }
    LogLine(L"[mods] %ls: %d modules in the process", why, n);
}

static void ModWatch() {
    Sleep(10000);
    ModScan(L"10s", false);
    Sleep(30000);
    ModScan(L"40s", false);
    Sleep(30000);
    ModScan(L"70s", true);   /* everything: the module owning the compile cache is not known for certain */
}

/* ---- reports ------------------------------------------------------------------------------------- */

static void StoreRow(wchar_t const* dir, wchar_t const* at) {
    wchar_t line[512] = {0};
    int n = swprintf_s(line, L"[scache] store %ls:", at);
    static wchar_t const* const files[] = {L"\\SCacheS.idx", L"\\SCacheS.val", L"\\SCacheS.lock"};
    int seen = 0;
    for (wchar_t const* f : files) {
        std::wstring p = std::wstring(dir) + f;
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fa)) continue;
        const unsigned long long sz = ((unsigned long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
        n += swprintf_s(line + n, 512 - (size_t)n, L" %ls=%llu", f + 1, sz);
        ++seen;
    }
    if (!seen) n += swprintf_s(line + n, 512 - (size_t)n, L" none");
    LogS(line);
}

static void Census() {
    LONG last[kScN];
    for (int i = 0; i < kScN; ++i) last[i] = -1;
    while (true) {
        Sleep(30000);
        if (g_mode <= 0) continue;
        wchar_t line[512] = {0};
        int n = swprintf_s(line, L"[scache] census:");
        bool changed = false;
        for (int i = 0; i < kScN; ++i) {
            const LONG c = g_calls[i];
            if (c == last[i]) continue;
            last[i] = c;
            changed = true;
            n += swprintf_s(line + n, 512 - (size_t)n, L" %hs=%ld/nz%ld", kName[i] + 12, (long)c,
                            (long)g_nz[i]);
        }
        if (changed) Log(line);
    }
}

// The package's app container folder, which is where the provider puts its store when nothing redirects it.
static std::wstring AcDir() {
    const std::string ls = LocalStateDir();
    if (ls.empty()) return std::wstring();
    std::string ac = ls;
    const size_t cut = ac.find_last_of("\\/");
    if (cut == std::string::npos) return std::wstring();
    ac = ac.substr(0, cut) + "\\AC";
    wchar_t wac[MAX_PATH] = {0};
    MultiByteToWideChar(CP_ACP, 0, ac.c_str(), -1, wac, MAX_PATH);
    return wac;
}

/* An existing folder can still refuse every file, so this writes a byte, flushes it and deletes it; the log
 * then says which step failed. */
static void ProbeWritable(std::wstring const& dir, wchar_t const* label) {
    if (dir.empty()) {
        LogLine(L"[scache] %ls: the path could not be resolved", label);
        return;
    }
    const std::wstring p = dir + L"\\scache_probe.tmp";
    FILE* f = nullptr;
    const errno_t e = _wfopen_s(&f, p.c_str(), L"wb");
    if (e != 0 || !f) {
        LogLine(L"[scache] %ls: NOT writable (open err %d) %ls", label, (int)e, dir.c_str());
        return;
    }
    fwrite("x", 1, 1, f);
    const bool flushed = (fflush(f) == 0);
    fclose(f);
    const bool removed = (DeleteFileW(p.c_str()) != 0);
    LogLine(L"[scache] %ls: writable (flush %d, delete %d) %ls", label, (int)flushed, (int)removed,
            dir.c_str());
}

static void WatchStore() {
    std::wstring dir = ((g_mode == 3 || g_mode >= 6) && !g_store.empty()) ? g_store : AcDir();
    if (dir.empty()) return;
    static const int at[] = {5, 25, 60, 120, 240, 420};
    int last = 0;
    for (int i = 0; i < (int)(sizeof at / sizeof at[0]); ++i) {
        Sleep((DWORD)(at[i] - last) * 1000);
        last = at[i];
        wchar_t tag[16] = {0};
        swprintf_s(tag, L"%ds", at[i]);
        StoreRow(dir.c_str(), tag);
    }
}

/* ---- the entry point ----------------------------------------------------------------------------- */

static void LoadIni(wchar_t const* path) {
    FILE* f = _wfopen(path, L"rt");
    if (!f) return;
    wchar_t line[256];
    while (fgetws(line, 256, f)) {
        std::wstring s(line);
        while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L' ')) s.pop_back();
        size_t i = 0;
        while (i < s.size() && s[i] == L' ') ++i;
        s = s.substr(i);
        if (s.empty() || s[0] == L'#') continue;
        if (s.compare(0, 5, L"mode=") == 0) g_mode = _wtoi(s.c_str() + 5);
        else if (s.compare(0, 5, L"mult=") == 0) g_mult = (unsigned)_wtoi(s.c_str() + 5);
        else if (s.compare(0, 5, L"path=") == 0) g_store = s.substr(5);
    }
    fclose(f);
}

static void Install() {
    /* Resolved once, here, while the application-model broker is still safe to call: every later line in this
     * file writes from a hook or a game thread, where it must not be. */
    {
        const std::string ls = LocalStateDir();
        if (!ls.empty()) {
            const int n = MultiByteToWideChar(CP_ACP, 0, ls.c_str(), -1, nullptr, 0);
            if (n > 0) {
                std::wstring w((size_t)n, L'\0');
                MultiByteToWideChar(CP_ACP, 0, ls.c_str(), -1, &w[0], n);
                while (!w.empty() && w.back() == L'\0') w.pop_back();
                g_logW = w + L"\\soulbrandt-uwp.log";
            }
        }
    }
    LoadIni(L"E:\\Soulbrandt\\scache.ini");
    wchar_t valve[16] = {0};
    if (GetEnvironmentVariableW(L"DES_SCACHE", valve, 16) && valve[0]) {
        const int env = _wtoi(valve);
        if (env) g_mode = env;   /* an ini's mode= wins only while the shell says nothing */
    }
    if (g_store.empty()) g_store = L"E:\\Soulbrandt\\scache";
    if (g_mult < 1) g_mult = 1;
    if (g_mode <= 0) {
        LogS(L"[scache] off (DES_SCACHE unset); the driver keeps its own 16 MiB store");
        return;
    }
    /* The driver resolves its nine exports once, inside its first device creation, and loads its provider in
     * that same window. No device exists yet, so the way in front of it is to load the driver first (D3D12Core's
     * later LoadLibraryW gets the same module back, dedup'ed by the loader) and redirect the two loader
     * imports it resolves through. The driver is otherwise left alone. */
    HMODULE drv = nullptr;
    static wchar_t const* const kDrivers[] = {L"umd12ddi_arden.dll", L"umd12ddi.dll"};
    for (wchar_t const* name : kDrivers) {
        bool preloaded = false;
        HMODULE u = GetModuleHandleW(name);
        if (!u) {
            u = LoadLibraryW(name);
            preloaded = true;
        }
        if (u) {
            LogLine(L"[scache] driver %ls %ls at 0x%p", name, preloaded ? L"preloaded" : L"already loaded",
                    (void*)u);
            drv = u;
            break;
        }
        LogLine(L"[scache] driver %ls will not load by name (err %lu); polling for it instead", name,
                GetLastError());
    }
    /* If the provider is already here the instant the driver is loaded, the driver resolved it from its own
     * DllMain -- before any IAT entry of ours could exist -- and no loader hook can ever see it. */
    {
        HMODULE prov = GetModuleHandleW(L"scache.dll");
        wchar_t provPath[MAX_PATH] = {0};
        if (prov) GetModuleFileNameW(prov, provPath, MAX_PATH);
        LogLine(L"[scache] right after the driver preload, scache.dll %ls",
                prov ? provPath : L"is NOT loaded yet (the driver resolves it later)");
    }
    if (drv) HookUmd();
    /* The provider is not preloaded: past builds that did so, or that patched its Create, removed the device
     * with no call reaching a thunk, so the module census is what names what is really in the process. */
    if (g_mode >= 4) {
        /* Presence only: load the provider and touch nothing, to answer whether having it loaded at all is
         * enough for a store to appear. */
        HMODULE prov = LoadLibraryW(L"scache.dll");
        wchar_t ppath[MAX_PATH] = {0};
        if (prov) GetModuleFileNameW(prov, ppath, MAX_PATH);
        LogLine(L"[scache] presence only (mode 4): scache.dll %ls at 0x%p",
                prov ? ppath : L"did not load", (void*)prov);
        /* Mode 5 also counts Create and logs its descriptor, still without modifying it. Mode 6 is the fix:
         * the store moves to E: (\\AC cannot be written on this console, so Create there always fails and the
         * platform then skips every cache call) and Create is resized, but only for the provider's own
         * descriptor. */
        if (g_mode >= 6) g_resizeOk = true;
        if (g_mode >= 5 && prov) Adopt(prov, L"presence, Create counted");
    }
    if (!g_umdHooked) UmdWatch();   /* only if the driver is not here yet; it logs either way */
    LogLine(L"[scache] mode %d, store %ls, x%u, driver hook %ls", g_mode, g_store.c_str(), g_mult,
            g_umdHooked ? L"in place" : L"MISSING (this run measures nothing)");
    /* Where a store would land in this mode, and whether that folder can really be written. */
    ProbeWritable(AcDir(), L"the \\AC store folder");
    ProbeWritable(g_store, L"the E: store folder");
    std::thread(Census).detach();
    std::thread(WatchStore).detach();
    std::thread(ModWatch).detach();
}

}   /* namespace scache */

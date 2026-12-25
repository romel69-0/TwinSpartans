// GoWC mod loader: the hook DLL (gowc_modhook.dll), loaded into gamesel.exe, gow1.exe and gow2.exe.
//
// The port reads all game data from one PSARC per game (GOW1/exec/gow1.psarc). It reads the archive's
// TOC once when it mounts it and then reads members by their offsets, through kernel32 file calls in the
// exe's import table. This DLL patches those calls so that the game sees a virtual archive:
//
//   [new header + TOC][the original archive data, unchanged][the mods' files, stored uncompressed]
//
// Members a mod replaces point into the last part; every other member points into the original data
// (its offset moved by the TOC's growth). Nothing on disk changes and nothing is copied.
// Which files: the launcher writes them to active_mods.txt next to this DLL (read_list).
// In gamesel.exe it also loads itself into the games it starts.
#include "common.h"

#include <stdarg.h>
#include <xinput.h>

static HMODULE g_self;
static wchar_t g_dir[1024];     // folder of this DLL
static wchar_t g_log[1024];

void mlog(const char* fmt, ...) {
    char buf[2048];
    int n = sprintf_s(buf, sizeof buf, "[%lu] ", GetCurrentProcessId());
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(buf + n, sizeof buf - n, fmt, ap);
    va_end(ap);
    if (n < 0 || n > (int)sizeof buf) n = (int)strlen(buf);
    HANDLE f = CreateFileW(g_log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD put;
    WriteFile(f, buf, (DWORD)n, &put, NULL);
    CloseHandle(f);
}

// ---- virtual archives

typedef struct {
    u64 vstart, size;
    HANDLE h;
} Mod;

typedef struct VFile {
    struct VFile* next;
    wchar_t key[1024];   // full path, lowercase
    int ok;              // 0: no mods for it (or it could not be read): the game reads the file as it is
    HANDLE real;         // our own handle on the archive
    u8* head;            // new header + TOC
    u64 head_len, shift, data_end, size;   // data_end: where the mods' part starts
    Mod* mods;
    u32 nmods;
    u64* trace;          // GOWC_TRACE=1: (offset << 16 | entry) of every member, sorted, to log which ones the game reads
    u32 ntrace;
    u8* seen;
} VFile;

typedef struct {
    HANDLE h;
    VFile* vf;
    u64 pos;
} Open;

static SRWLOCK g_lock = SRWLOCK_INIT;   // the lists
static SRWLOCK g_io = SRWLOCK_INIT;     // reads and file positions
static VFile* g_vfiles;
static Open g_open[64];
static volatile LONG g_nopen;

static BOOL is_psarc(const wchar_t* p) {
    size_t n = p ? wcslen(p) : 0;
    return n > 6 && !_wcsicmp(p + n - 6, L".psarc");
}

// The launcher's list of files to replace (active_mods.txt next to this DLL, UTF-8), one per line:
// <archive file name> TAB <member> TAB <mod file>, e.g. gow1.psarc	/wad/r_perm.wad_ps3	D:\...\r_perm.wad_ps3.
// The launcher already settled the load order: one line per member.
// A mod file starting with '@' names another member of the same archive (alias[i] = its entry), e.g.
// gow2.psarc	/wad/r_hero01.wad_ps3	@/wad/r_hero12.wad_ps3: the game reads r_hero12's bytes for r_hero01.
// The later line for a member wins, disk file or alias.
// A /wad/<name>.wad_ps3 the game does not have becomes a new entry: a level of its own (the level select lists it).
#define MAX_NEW 64
void levelmenu_add(const char* name);   // levelmenu.c

static u32 toc_add(Toc* t, const char* member) {
    u64 table = (u64)t->esz * t->count, rest = t->toc_len - 32 - table;
    u8* n = (u8*)calloc(1, (size_t)(table + t->esz + rest));
    if (!n) return 0;
    memcpy(n, t->toc, (size_t)table);
    md5(member, (u32)strlen(member), n + table);
    memcpy(n + table + t->esz, t->toc + table, (size_t)rest);
    free(t->toc);
    t->toc = n;
    t->toc_len += t->esz;
    return t->count++;
}

// the level's name in its own letter case: the file's first record is called WAD_<name>
static BOOL new_level_name(const char* member, const wchar_t* file, char* name) {
    const char* stem = strncmp(member, "/wad/", 5) ? "" : member + 5;
    size_t n = strcspn(stem, ".");
    u8 b[33] = {0};
    DWORD got = 0;
    if (!n || n > 9 || strcmp(stem + n, ".wad_ps3")) return FALSE;   // the game keeps ten bytes for a level's name
    HANDLE h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    BOOL ok = pread_at(h, 0, b, 32, &got) && got == 32 && !memcmp(b + 8, "WAD_", 4) && strlen((char*)b + 12) == n && !_strnicmp((char*)b + 12, stem, n);
    CloseHandle(h);
    if (ok) memcpy(name, b + 12, n + 1);
    return ok;
}

static void read_list(const wchar_t* archive, Toc* t, wchar_t** pick, u32* alias, u32* news, const char* game) {
    wchar_t path[1024];
    _snwprintf_s(path, 1024, _TRUNCATE, L"%s\\active_mods.txt", g_dir);
    FILE* f;
    if (_wfopen_s(&f, path, L"rb")) {
        mlog("%s: no %ls, mods off\n", game, path);
        return;
    }
    char line[4096];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char* m = strchr(line, '\t');
        char* file = m ? strchr(m + 1, '\t') : NULL;
        if (!file) continue;
        *m++ = 0;
        *file++ = 0;
        wchar_t arc[MAX_PATH], wfile[1024];
        MultiByteToWideChar(CP_UTF8, 0, line, -1, arc, MAX_PATH);
        MultiByteToWideChar(CP_UTF8, 0, file, -1, wfile, 1024);
        if (_wcsicmp(arc, archive)) continue;
        u32 i = toc_find(t, m);
        char level[10];
        if (!i && *news < MAX_NEW && new_level_name(m, wfile, level) && (i = toc_add(t, m)) != 0) {
            ++*news;
            mlog("%s: new level %s\n", game, level);
            if (!strcmp(game, "gow1")) levelmenu_add(level);
        }
        if (!i) {
            mlog("%s: %s is not a file of the game, ignored\n", game, m);
            continue;
        }
        u32 s = *file == '@' ? toc_find(t, file + 1) : 0;
        if (*file == '@' && !s) {
            mlog("%s: %s is not a file of the game, alias ignored\n", game, file + 1);
            continue;
        }
        free(pick[i]);
        pick[i] = s ? NULL : _wcsdup(wfile);
        alias[i] = s;
        if (s) mlog("%s: %s now reads %s\n", game, m, file + 1);
    }
    fclose(f);
}

static int cmp_u64(const void* a, const void* b) {
    u64 x = *(const u64*)a, y = *(const u64*)b;
    return x < y ? -1 : x > y;
}

// builds the virtual archive for key (called once per path, under g_lock)
static void vfile_build(VFile* vf) {
    const wchar_t* base = wcsrchr(vf->key, L'\\');
    base = base ? base + 1 : vf->key;
    char game[64];
    size_t gl = 0;
    for (; base[gl] && base[gl] != L'.' && gl < sizeof game - 1; gl++) game[gl] = (char)base[gl];
    game[gl] = 0;

    vf->real = CreateFileW(vf->key, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER rs;
    Toc t;
    if (vf->real == INVALID_HANDLE_VALUE || !GetFileSizeEx(vf->real, &rs) || !toc_read(vf->real, &t)) {
        mlog("%s: can't read %ls as a PSARC, mods off\n", game, vf->key);
        return;
    }
    u32 old_toc = t.toc_len, news = 0;
    wchar_t** pick = calloc(t.count + MAX_NEW, sizeof(wchar_t*));
    u32* alias = calloc(t.count + MAX_NEW, sizeof(u32));
    read_list(base, &t, pick, alias, &news, game);
    u32 naliases = 0;
    for (u32 i = 1; i < t.count; i++) naliases += alias[i] != 0;

    // open the picked files, count their blocks
    u32 nmods = 0;
    u64 new_blocks = 0, mods_total = 0;
    Mod* mods = calloc(t.count, sizeof(Mod));
    u32* idx = calloc(t.count, sizeof(u32));
    for (u32 i = 1; i < t.count; i++) {
        if (!pick[i]) continue;
        HANDLE h = CreateFileW(pick[i], GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        LARGE_INTEGER sz;
        if (h == INVALID_HANDLE_VALUE || !GetFileSizeEx(h, &sz)) {
            mlog("%s: can't open %ls (%lu), skipped\n", game, pick[i], GetLastError());
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
            continue;
        }
        mods[nmods].h = h;
        mods[nmods].size = (u64)sz.QuadPart;
        idx[nmods++] = i;
        new_blocks += (mods[nmods - 1].size + t.bs - 1) / t.bs;
        mods_total += (u64)sz.QuadPart;
        mlog("%s: replacing with %ls (%llu bytes, was %llu)\n", game, pick[i], (u64)sz.QuadPart, toc_size(&t, i));
    }
    for (u32 i = 0; i < t.count; i++) free(pick[i]);
    free(pick);
    if (!nmods && !naliases) {
        mlog("%s: no mods\n", game);
        free(alias);
        free(mods);
        free(idx);
        free(t.toc);
        CloseHandle(vf->real);
        return;
    }

    u64 table = (u64)t.esz * t.count;
    u64 head_len = 32 + table + (t.nblocks + new_blocks) * t.width;
    if (head_len > 0xffffffffull) {
        mlog("%s: TOC too big\n", game);
        free(alias);
        return;
    }
    u8* head = calloc(1, (size_t)head_len);
    memcpy(head, t.hdr, 32);
    wr32(head + 12, (u32)head_len);
    wr32(head + 20, t.count);
    memcpy(head + 32, t.toc, (size_t)(t.toc_len - 32));   // entries + old block table
    vf->shift = head_len - old_toc;
    vf->data_end = head_len + ((u64)rs.QuadPart - old_toc);
    for (u32 i = 0; i < t.count; i++) {
        u8* e = head + 32 + (u64)i * t.esz;
        wr40(e + 25, rd40(e + 25) + vf->shift);
    }
    u8* bt = head + 32 + table + (u64)t.nblocks * t.width;   // the new blocks' sizes
    u32 block = t.nblocks;
    u64 at = vf->data_end;
    for (u32 k = 0; k < nmods; k++) {
        u8* e = head + 32 + (u64)idx[k] * t.esz;
        wr32(e + 16, block);
        wr40(e + 20, mods[k].size);
        wr40(e + 25, at);
        mods[k].vstart = at;
        for (u64 done = 0; done < mods[k].size; done += t.bs, block++) {
            u64 len = mods[k].size - done < t.bs ? mods[k].size - done : t.bs;
            u32 v = len == t.bs ? 0 : (u32)len;   // stored block: size == length (0 = a full block)
            for (u32 w = 0; w < t.width; w++) *bt++ = (u8)(v >> (8 * (t.width - 1 - w)));
        }
        at += mods[k].size;
    }
    // aliases: take the source's block, size and offset (already shifted, or a mod's), keep the target's md5.
    // shortcut: an alias of an alias depends on line order, chains are not resolved.
    for (u32 i = 1; i < t.count; i++)
        if (alias[i]) memcpy(head + 32 + (u64)i * t.esz + 16, head + 32 + (u64)alias[i] * t.esz + 16, 14);
    free(alias);
    vf->head = head;
    vf->head_len = head_len;
    vf->size = at;
    vf->mods = mods;
    vf->nmods = nmods;
    vf->ok = 1;
    char tr[8];
    if (GetEnvironmentVariableA("GOWC_TRACE", tr, sizeof tr) && tr[0] == '1' && t.count < 0x10000) {
        vf->trace = calloc(t.count, sizeof(u64));
        vf->seen = calloc(t.count, 1);
        for (u32 i = 1; i < t.count; i++) vf->trace[vf->ntrace++] = rd40(head + 32 + (u64)i * t.esz + 25) << 16 | i;
        qsort(vf->trace, vf->ntrace, sizeof(u64), cmp_u64);
    }
    free(idx);
    free(t.toc);
    mlog("%s: %u file(s) replaced or added (%u new), %u aliased; archive %llu -> %llu bytes\n", game, nmods, news, naliases, (u64)rs.QuadPart, vf->size);
}

static VFile* vfile_get(const wchar_t* path) {
    wchar_t key[1024];
    DWORD n = GetFullPathNameW(path, 1024, key, NULL);
    if (!n || n >= 1024) return NULL;
    for (wchar_t* p = key; *p; p++) *p = *p == L'/' ? L'\\' : towlower(*p);
    VFile* vf;
    for (vf = g_vfiles; vf; vf = vf->next) {
        if (!wcscmp(vf->key, key)) return vf->ok ? vf : NULL;
    }
    vf = calloc(1, sizeof *vf);
    wcscpy_s(vf->key, 1024, key);
    vf->next = g_vfiles;
    g_vfiles = vf;
    vfile_build(vf);
    return vf->ok ? vf : NULL;
}

// logs the first read of each member (GOWC_TRACE=1): the entry number is the line in the archive's file list
static void trace_read(VFile* vf, u64 off) {
    u32 lo = 0, hi = vf->ntrace;
    while (hi - lo > 1) {
        u32 mid = (lo + hi) / 2;
        if ((vf->trace[mid] >> 16) <= off) lo = mid; else hi = mid;
    }
    u32 e = (u32)(vf->trace[lo] & 0xffff);
    if (!vf->ntrace || (vf->trace[lo] >> 16) > off || vf->seen[e]) return;
    vf->seen[e] = 1;
    mlog("read entry %u\n", e);
}

static BOOL vread(VFile* vf, u64 off, u8* buf, DWORD n, DWORD* got) {
    DWORD total = 0;
    while (total < n && off < vf->size) {
        u64 left = n - total;
        DWORD k = 0;
        if (off < vf->head_len) {
            k = (DWORD)min(left, vf->head_len - off);
            memcpy(buf + total, vf->head + off, k);
        } else if (off < vf->data_end) {
            if (!pread_at(vf->real, off - vf->shift, buf + total, (DWORD)min(left, vf->data_end - off), &k)) return FALSE;
        } else {
            Mod* m = NULL;
            for (u32 i = 0; i < vf->nmods; i++) {
                if (off >= vf->mods[i].vstart && off < vf->mods[i].vstart + vf->mods[i].size) m = &vf->mods[i];
            }
            if (!m) break;
            if (!pread_at(m->h, off - m->vstart, buf + total, (DWORD)min(left, m->vstart + m->size - off), &k))
                return FALSE;
        }
        if (!k) break;
        total += k;
        off += k;
    }
    *got = total;
    return TRUE;
}

static Open* open_find(HANDLE h) {
    if (!g_nopen || h == INVALID_HANDLE_VALUE || !h) return NULL;
    Open* r = NULL;
    AcquireSRWLockShared(&g_lock);
    for (int i = 0; i < 64; i++) {
        if (g_open[i].h == h) {
            r = &g_open[i];
            break;
        }
    }
    ReleaseSRWLockShared(&g_lock);
    return r;
}

// ---- hooks (installed in the exe's import table only: this DLL's own calls are the real ones)

static HANDLE WINAPI hk_CreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp,
                                   DWORD flags, HANDLE tmpl) {
    HANDLE h = CreateFileW(path, access, share, sa, disp, flags, tmpl);
    if (h != INVALID_HANDLE_VALUE && !(access & (GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA)) &&
        is_psarc(path)) {
        DWORD e = GetLastError();
        AcquireSRWLockExclusive(&g_lock);
        VFile* vf = vfile_get(path);
        if (vf) {
            for (int i = 0; i < 64; i++) {
                if (!g_open[i].h) {
                    g_open[i].h = h;
                    g_open[i].vf = vf;
                    g_open[i].pos = 0;
                    InterlockedIncrement(&g_nopen);
                    break;
                }
            }
        }
        ReleaseSRWLockExclusive(&g_lock);
        SetLastError(e);
    }
    return h;
}

static BOOL WINAPI hk_ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD read, LPOVERLAPPED ov) {
    Open* o = open_find(h);
    if (!o) return ReadFile(h, buf, n, read, ov);
    AcquireSRWLockExclusive(&g_io);
    u64 off = ov ? ((u64)ov->OffsetHigh << 32 | ov->Offset) : o->pos;
    DWORD got = 0;
    BOOL ok = vread(o->vf, off, buf, n, &got);
    if (o->vf->seen && off >= o->vf->head_len) trace_read(o->vf, off);
    o->pos = off + got;
    ReleaseSRWLockExclusive(&g_io);
    if (read) *read = got;
    if (ov) {
        ov->Internal = 0;
        ov->InternalHigh = got;
    }
    if (!ok) {
        SetLastError(ERROR_READ_FAULT);
        return FALSE;
    }
    if (ov && n && !got) {   // what Windows does for a positional read past the end
        SetLastError(ERROR_HANDLE_EOF);
        return FALSE;
    }
    return TRUE;
}

static BOOL WINAPI hk_SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, PLARGE_INTEGER newp, DWORD method) {
    Open* o = open_find(h);
    if (!o) return SetFilePointerEx(h, dist, newp, method);
    AcquireSRWLockExclusive(&g_io);
    long long base = method == FILE_BEGIN ? 0 : method == FILE_CURRENT ? (long long)o->pos : (long long)o->vf->size;
    long long np = base + dist.QuadPart;
    if (np >= 0) o->pos = (u64)np;
    ReleaseSRWLockExclusive(&g_io);
    if (np < 0) {
        SetLastError(ERROR_NEGATIVE_SEEK);
        return FALSE;
    }
    if (newp) newp->QuadPart = np;
    return TRUE;
}

static BOOL WINAPI hk_GetFileSizeEx(HANDLE h, PLARGE_INTEGER size) {
    Open* o = open_find(h);
    if (!o) return GetFileSizeEx(h, size);
    size->QuadPart = (LONGLONG)o->vf->size;
    return TRUE;
}

static BOOL WINAPI hk_GetFileInformationByHandle(HANDLE h, LPBY_HANDLE_FILE_INFORMATION fi) {
    BOOL ok = GetFileInformationByHandle(h, fi);
    Open* o = ok ? open_find(h) : NULL;
    if (o) {
        fi->nFileSizeHigh = (DWORD)(o->vf->size >> 32);
        fi->nFileSizeLow = (DWORD)o->vf->size;
    }
    return ok;
}

static BOOL WINAPI hk_GetFileInformationByHandleEx(HANDLE h, FILE_INFO_BY_HANDLE_CLASS cls, LPVOID info, DWORD n) {
    BOOL ok = GetFileInformationByHandleEx(h, cls, info, n);
    Open* o = ok && cls == FileStandardInfo ? open_find(h) : NULL;
    if (o) {
        FILE_STANDARD_INFO* s = info;
        s->EndOfFile.QuadPart = (LONGLONG)o->vf->size;
        s->AllocationSize.QuadPart = (LONGLONG)o->vf->size;
    }
    return ok;
}

static BOOL WINAPI hk_GetFileAttributesExW(LPCWSTR path, GET_FILEEX_INFO_LEVELS lvl, LPVOID info) {
    BOOL ok = GetFileAttributesExW(path, lvl, info);
    if (ok && lvl == GetFileExInfoStandard && is_psarc(path)) {
        AcquireSRWLockExclusive(&g_lock);
        VFile* vf = vfile_get(path);
        ReleaseSRWLockExclusive(&g_lock);
        if (vf) {
            WIN32_FILE_ATTRIBUTE_DATA* a = info;
            a->nFileSizeHigh = (DWORD)(vf->size >> 32);
            a->nFileSizeLow = (DWORD)vf->size;
        }
    }
    return ok;
}

static BOOL WINAPI hk_CloseHandle(HANDLE h) {
    if (open_find(h)) {
        AcquireSRWLockExclusive(&g_lock);
        for (int i = 0; i < 64; i++) {
            if (g_open[i].h == h) {
                g_open[i].h = NULL;
                InterlockedDecrement(&g_nopen);
            }
        }
        ReleaseSRWLockExclusive(&g_lock);
    }
    return CloseHandle(h);
}

// the launcher starts the games: load this DLL into them too
static BOOL is_game(const char* s) {
    if (!s) return FALSE;
    char low[2048];
    size_t i = 0;
    for (; s[i] && i < sizeof low - 1; i++) low[i] = (char)tolower((u8)s[i]);
    low[i] = 0;
    return strstr(low, "gow1.exe") || strstr(low, "gow2.exe") || strstr(low, "gamesel.exe");
}

// the loader starts gamesel without a console; a game it starts would get a console window of its own
static DWORD no_console(DWORD flags) {
    return flags & (CREATE_NEW_CONSOLE | DETACHED_PROCESS) ? 0 : CREATE_NO_WINDOW;
}

static void after_create(BOOL ok, DWORD flags, LPPROCESS_INFORMATION pi, const char* what) {
    if (!ok) return;
    wchar_t dll[1024];
    GetModuleFileNameW(g_self, dll, 1024);
    if (!inject_dll(pi->hProcess, pi->hThread, dll)) mlog("could not load the mod loader into %s (%lu)\n", what, GetLastError());
    if (!(flags & CREATE_SUSPENDED)) ResumeThread(pi->hThread);
}

static BOOL WINAPI hk_CreateProcessW(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta,
                                     BOOL inherit, DWORD flags, LPVOID env, LPCWSTR cwd, LPSTARTUPINFOW si,
                                     LPPROCESS_INFORMATION pi) {
    char name[2048];
    sprintf_s(name, sizeof name, "%ls %ls", app ? app : L"", cmd ? cmd : L"");
    if (!is_game(name)) return CreateProcessW(app, cmd, pa, ta, inherit, flags, env, cwd, si, pi);
    BOOL ok = CreateProcessW(app, cmd, pa, ta, inherit, flags | CREATE_SUSPENDED | no_console(flags), env, cwd, si, pi);
    mlog("start %s: %s\n", name, ok ? "ok" : "failed");
    after_create(ok, flags, pi, name);
    return ok;
}

static BOOL WINAPI hk_CreateProcessA(LPCSTR app, LPSTR cmd, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta,
                                     BOOL inherit, DWORD flags, LPVOID env, LPCSTR cwd, LPSTARTUPINFOA si,
                                     LPPROCESS_INFORMATION pi) {
    char name[2048];
    sprintf_s(name, sizeof name, "%s %s", app ? app : "", cmd ? cmd : "");
    if (!is_game(name)) return CreateProcessA(app, cmd, pa, ta, inherit, flags, env, cwd, si, pi);
    BOOL ok = CreateProcessA(app, cmd, pa, ta, inherit, flags | CREATE_SUSPENDED | no_console(flags), env, cwd, si, pi);
    mlog("start %s: %s\n", name, ok ? "ok" : "failed");
    after_create(ok, flags, pi, name);
    return ok;
}

DWORD WINAPI lm_XInputGetState(DWORD i, XINPUT_STATE* s);
SHORT WINAPI lm_GetAsyncKeyState(int vk);
void levelmenu_start(const wchar_t* dir);
void spawner_start(const wchar_t* dir);
void items_start(const wchar_t* dir);
void heroheap_start(const wchar_t* dir);
void combat_start(const wchar_t* dir, int two);
void gow2_start(const wchar_t* dir, int levels, int enemies, int items);   // gow2.c
void graphics_start(const wchar_t* dir);   // graphics.cpp
void gfxmenu_start(const wchar_t* dir);    // gfxmenu.c
void textures_start(const wchar_t* dir, int two);   // textures.c
void texcheck_start(void);                 // texcheck.c

HRESULT WINAPI rtx_D3D12CreateDevice(void* adapter, int level, const GUID* iid, void** out);
static int list_has(const char* word);

static const struct {
    const char* name;
    void* fn;
} g_hooks[] = {
    {"CreateFileW", hk_CreateFileW},
    {"ReadFile", hk_ReadFile},
    {"SetFilePointerEx", hk_SetFilePointerEx},
    {"GetFileSizeEx", hk_GetFileSizeEx},
    {"GetFileInformationByHandle", hk_GetFileInformationByHandle},
    {"GetFileInformationByHandleEx", hk_GetFileInformationByHandleEx},
    {"GetFileAttributesExW", hk_GetFileAttributesExW},
    {"CloseHandle", hk_CloseHandle},
    {"CreateProcessW", hk_CreateProcessW},
    {"CreateProcessA", hk_CreateProcessA},
    {"XInputGetState", lm_XInputGetState},     // levelmenu.c
    {"GetAsyncKeyState", lm_GetAsyncKeyState},
    {"D3D12CreateDevice", rtx_D3D12CreateDevice},   // rtx.cpp; only with the ray tracing tick (patch_imports)
};

static int patch_imports(HMODULE m) {
    u8* base = (u8*)m;
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return 0;
    int patched = 0;
    for (IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++) {
        IMAGE_THUNK_DATA64* names = (IMAGE_THUNK_DATA64*)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA64* iat = (IMAGE_THUNK_DATA64*)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, iat++) {
            if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)) continue;
            const char* name = ((IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData))->Name;
            for (size_t k = 0; k < sizeof g_hooks / sizeof g_hooks[0]; k++) {
                if (strcmp(name, g_hooks[k].name) || (!strncmp(name, "D3D12", 5) && !list_has("rtx"))) continue;
                DWORD old;
                VirtualProtect(&iat->u1.Function, 8, PAGE_READWRITE, &old);
                iat->u1.Function = (ULONGLONG)g_hooks[k].fn;
                VirtualProtect(&iat->u1.Function, 8, old, &old);
                patched++;
            }
        }
    }
    return patched;
}

// Cutscene skipper (GoW1, "skip_movies" line in active_mods.txt). The port lets a button end a movie only
// once that movie has been seen (src/gow1/game/script_requests.cpp), and never the new game's intro
// (game_flow.cpp). The movie player is one global, g_movie (MoviePlayer in src/engine/platform/movie.h),
// somewhere in gow1.exe's .data. This thread finds it by its fields while the first movie starts, then keeps
// its "skippable" flag on whenever a movie plays: cross, circle, square or triangle then end it.
#define MV_STAGE     0x614   // big-endian s32: 0 no movie, 1..10 starting, 11 playing
#define MV_SKIPPABLE 0x61c   // u8
#define MV_NAME      0x664   // char[0x80]: the movie's name without extension
#define MV_6F0       0x6f0   // big-endian u32: 1 once a movie was started
#define MV_SIZE      0x790

static u32 be32(const volatile u8* p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

static int movie_player_at(const volatile u8* p) {
    u32 stage = be32(p + MV_STAGE);
    if (stage < 1 || stage > 11 || be32(p + MV_6F0) != 1) return 0;
    int n = 0;
    for (; n < 16 && p[MV_NAME + n]; n++) {
        char c = (char)p[MV_NAME + n];
        if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') && c != '_') return 0;
    }
    return n >= 3 && n < 16;
}

static DWORD WINAPI skipper(void* arg) {
    u8* base = (u8*)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    volatile u8 *lo = NULL, *hi = NULL, *mv = NULL;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (!memcmp(sec[i].Name, ".data", 6)) {
            lo = base + sec[i].VirtualAddress;
            hi = lo + sec[i].Misc.VirtualSize - MV_SIZE;
        }
    if (!lo) {
        mlog("cutscene skipper: no .data section, off\n");
        return 0;
    }
    for (;;) {
        if (!mv) {
            Sleep(100);
            for (volatile u8* p = lo; p < hi; p += 4)
                if (movie_player_at(p)) {
                    mv = p;
                    mlog("cutscene skipper: movie player found at exe+0x%llx (movie %s)\n",
                         (unsigned long long)(p - base), (const char*)(p + MV_NAME));
                    break;
                }
            continue;
        }
        if (be32(mv + MV_STAGE) != 0 && !mv[MV_SKIPPABLE]) mv[MV_SKIPPABLE] = 1;
        Sleep(5);
    }
}

// the launcher's options: lines without tabs in active_mods.txt
static int list_has(const char* word) {
    wchar_t path[1024];
    _snwprintf_s(path, 1024, _TRUNCATE, L"%s\\active_mods.txt", g_dir);
    FILE* f;
    if (_wfopen_s(&f, path, L"rb")) return 0;
    char line[4096];
    int found = 0;
    while (!found && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        found = !strcmp(line, word);
    }
    fclose(f);
    return found;
}

// a test aid: with GOWC_HITLOG set, the port's own stderr lines (moves, hits) go to hitlog.txt beside the DLL: started from
// a window program the game has no stderr
static void keep_stderr(void) {
    wchar_t on[4], path[1024];
    if (!GetEnvironmentVariableW(L"GOWC_HITLOG", on, 4)) return;
    HMODULE c = GetModuleHandleW(L"ucrtbase.dll");
    void* (*iob)(unsigned) = c ? (void*)GetProcAddress(c, "__acrt_iob_func") : NULL;
    void* (*reopen)(const wchar_t*, const wchar_t*, void*) = c ? (void*)GetProcAddress(c, "_wfreopen") : NULL;
    int (*setbuf_)(void*, char*, int, size_t) = c ? (void*)GetProcAddress(c, "setvbuf") : NULL;
    if (!iob || !reopen || !setbuf_) return;
    _snwprintf_s(path, 1024, _TRUNCATE, L"%s\\hitlog.txt", g_dir);
    if (reopen(path, L"w", iob(2))) setbuf_(iob(2), NULL, _IONBF, 0);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    g_self = inst;
    DisableThreadLibraryCalls(inst);
    GetModuleFileNameW(inst, g_dir, 1024);
    wchar_t* s = wcsrchr(g_dir, L'\\');
    if (s) *s = 0;
    _snwprintf_s(g_log, 1024, _TRUNCATE, L"%s\\modloader.log", g_dir);
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    int n = patch_imports(GetModuleHandleW(NULL));
    mlog("loaded into %ls (%d calls hooked)\n", exe, n);
    const wchar_t* name = wcsrchr(exe, L'\\');
    int one = name && !_wcsicmp(name + 1, L"gow1.exe"), two = name && !_wcsicmp(name + 1, L"gow2.exe");
    if (two) { keep_stderr(); gow2_start(g_dir, list_has("level_menu"), list_has("spawner"), list_has("items")); combat_start(g_dir, 1); }
    if (one) { keep_stderr(); heroheap_start(g_dir); combat_start(g_dir, 0); }
    if ((one || two) && list_has("skip_movies")) {
        mlog("cutscene skipper on\n");
        CloseHandle(CreateThread(NULL, 0, skipper, NULL, 0, NULL));
    }
    if (one && list_has("level_menu")) levelmenu_start(g_dir);
    if (one && list_has("spawner")) spawner_start(g_dir);
    if (one && list_has("items")) items_start(g_dir);
    if (one || two) texcheck_start();
    if ((one || two) && list_has("textures")) textures_start(g_dir, two);
    if ((one || two) && list_has("graphics")) { graphics_start(g_dir); gfxmenu_start(g_dir); }
    return TRUE;
}

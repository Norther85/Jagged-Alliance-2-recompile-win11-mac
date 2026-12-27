/*
 * Jagged Alliance 2 - static recompilation host.
 * Derived from the Commandos: Beyond the Call of Duty host
 * (Commandos-Ammo-Pack-recompilation-win11-mac, ammo-recomp/src/runtime/host.c:
 * DirectDraw kept in a window, the presenter, the CD) and the Desperados host
 * (desperados-recomp/src/runtime/host.c: the drop-in install, the log).
 *
 * A 32-bit host on pcrecomp's runtime/native32 (the native bridge, callbacks
 * and machine lock; see its header). One guest module, lifted: ja2.exe
 * (Sir-Tech Canada / Strategy First, v1.12 "Build 04.12.02", GOG build 4,
 * linked 2002-12-13, MSVC with a static CRT), at its linked base 0x00400000.
 * Its other DLLs load natively from the game folder: mss32.dll (Miles Sound
 * System) and Smackw32.dll (Smacker video). DirectDraw goes through
 * native32's own wrapper (the system's ddraw.dll, kept in a window), so the
 * game folder's DDrawCompat ddraw.dll stays out (the system copy is loaded
 * first, by path).
 *
 * What this file stands in for (JA2's own checks and quirks):
 *   - the CD: the game wants a CD-ROM drive with DATA\{INTRO,LOADSCREENS,MAPS,
 *     NPC_SPEECH,SPEECH}.SLF, the letter from ..\Ja2.ini [Ja2 Settings] CD.
 *     The game folder's own drive is told it is the CD, and paths on it are
 *     read from the game folder (where the GOG release keeps everything);
 *   - ..\Ja2.ini / ..\Ja2.set: the game reads and writes them relative to a
 *     working directory it changes; they map to the game folder's own;
 *   - HKCU\Software\Wizardry8\Wizardry8key: served from ja2.reg beside the
 *     host (native32_registry), never the real registry;
 *   - the picture: DirectDraw kept in the window (native32_dd_windowed) and
 *     each frame shown by pcrecomp's presenter.
 *
 * Two ways to run:
 *   - installed (build.ps1): this program IS the game's ja2.exe. It finds
 *     ja2.recomp.img (the rebased image) beside itself, takes its own folder
 *     as the game's, starts the game with no flags needed, and passes every
 *     argument it does not know to the game (/NOSOUND, ...). The original exe
 *     is kept as ja2.original.exe.
 *   - development: build\ja2.exe --run [--game game] [--rebased work\rebased]
 *
 * It is linked for the Windows subsystem (no console window when GOG or
 * Explorer starts it). Its log goes to the standard handles when they were
 * redirected or a console is there to attach to, otherwise to
 * ja2_recomp.log beside it; a crash report to ja2_crash.log.
 *
 * Linked at /BASE:0x60000000 (CMakeLists.txt) so 0x00400000 is free.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ctype.h>
#include <dbghelp.h>
#include <mmsystem.h>
#define COBJMACROS
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <share.h>
#pragma comment(lib, "winmm.lib")

#include "native32.h"
#include "recomp_trace.h"
#include "present/present.h"

/* ---- the guest module: same base as tools/rebase.py ---------------------- */
#define EXE_NAME "ja2.exe"
#define EXE_BASE 0x00400000u
#define IMAGE_NAME "ja2.recomp.img"   /* the installed image, beside the host */

static char g_game_dir[MAX_PATH];
static char g_host_dir[MAX_PATH];
static char g_image[MAX_PATH];
static char g_guest_cmdline[4096];
static char g_cd_letter;              /* the game folder's drive letter, the "CD" */
static DWORD g_watchdog_s;
static int g_installed;
static int g_classic;                 /* --classic: the game's own blits, no presenter */
static int g_debug_files = 1;         /* log the ini, volume and redirected file calls */
/* Bisecting a lift bug (pcrecomp docs/HYBRID.md): --native runs the original
 * exe's own machine code, --lift-range LO HI runs the lifted body of every
 * function in [LO, HI) inside it (more than one range allowed). */
static int g_native;
static uint32_t g_lift_lo[16], g_lift_hi[16];
static int g_lift_n;

#define ARG(n) MEM32(g_esp + 4 + 4 * (n))

static IMAGE_NT_HEADERS32* nt_of(uint32_t base) {
    uint8_t* b = (uint8_t*)(uintptr_t)base;
    return (IMAGE_NT_HEADERS32*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
}

static int is_exe_name(const char* path) {
    const char* p = path;
    for (const char* s = path; *s; s++)
        if (*s == '\\' || *s == '/' || *s == ':') p = s + 1;
    return !_stricmp(p, EXE_NAME);
}

static int file_exists(const char* p) {
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static const char* base_name(const char* p) {
    const char* b = p;
    for (const char* s = p; *s; s++)
        if (*s == '\\' || *s == '/' || *s == ':') b = s + 1;
    return b;
}

/* ---- the game's own files: ..\Ja2.ini, ..\Ja2.set -------------------------
 * The game reads and writes them by that name (a profile API or a file call),
 * wherever its working directory happens to be: they map to the game folder's
 * own Ja2.ini and Ja2.set. */
static int is_game_doc(const char* p) {
    return p && (!_stricmp(base_name(p), "Ja2.ini") || !_stricmp(base_name(p), "Ja2.set"));
}

static const char* map_doc(const char* p, char* out, size_t n) {
    if (!is_game_doc(p)) return p;
    _snprintf(out, n - 1, "%s\\%s", g_game_dir, base_name(p));
    out[n - 1] = 0;
    return out;
}

/* A path on the game's own drive, made a path in the game folder (out), or 0.
 * The CD's paths (X:\DATA\INTRO.SLF, the data root's X:\DATA\BINARYDATA\...)
 * all land here, where the GOG release keeps the files. */
static int cd_path(const char* p, char* out, size_t n) {
    if (!g_cd_letter || !p || (p[0] & ~0x20) != g_cd_letter || p[1] != ':') return 0;
    const char* rest = p + 2;
    while (*rest == '\\' || *rest == '/') rest++;
    if (!*rest) return 0;                       /* the root itself: GetDriveTypeA's */
    _snprintf(out, n - 1, "%s\\%s", g_game_dir, rest);
    out[n - 1] = 0;
    return 1;
}

static const char* map_file(const char* p, char* out, size_t n) {
    if (is_game_doc(p)) return map_doc(p, out, n);
    if (cd_path(p, out, n)) return out;
    return p;
}

/* ---- the loader's shims (stdcall, arguments from g_esp) ----------------- */

static void shim_GetModuleHandleA(void) {
    const char* name = (const char*)(uintptr_t)ARG(0);
    g_eax = (!name || is_exe_name(name)) ? EXE_BASE : (uint32_t)(uintptr_t)GetModuleHandleA(name);
    g_esp += 4 + 1 * 4;
}

static void shim_GetModuleFileNameA(void) {
    char* out = (char*)(uintptr_t)ARG(1);
    uint32_t size = ARG(2);
    if (!ARG(0) || ARG(0) == EXE_BASE) {
        char path[MAX_PATH];
        _snprintf(path, sizeof path - 1, "%s\\%s", g_game_dir, EXE_NAME);
        path[MAX_PATH - 1] = 0;
        uint32_t len = (uint32_t)strlen(path);
        if (size) {
            uint32_t k = len < size ? len : size - 1;
            memcpy(out, path, k);
            out[k] = 0;
            len = k;
        }
        g_eax = len;
    } else {
        g_eax = GetModuleFileNameA((HMODULE)(uintptr_t)ARG(0), out, size);
    }
    g_esp += 4 + 3 * 4;
}

/* A message box is logged as well as shown: the game's errors (a missing CD,
 * a failed video mode) are what a test run needs to see. */
static void shim_MessageBoxA(void) {
    fprintf(stderr, "[messagebox] %s: %s\n", (char*)(uintptr_t)ARG(2), (char*)(uintptr_t)ARG(1));
    g_eax = MessageBoxA((HWND)(uintptr_t)ARG(0), (char*)(uintptr_t)ARG(1), (char*)(uintptr_t)ARG(2), ARG(3));
    g_esp += 4 + 4 * 4;
}

/* A bug of the game's own. Quitting, an exit routine of its Miles code
 * (sub_005F9970) shuts the sound system down, which frees every channel; only
 * then does its sound manager (sub_0046E030) stop and release the channels still
 * open, and the click of the Quit button is always one. In 1999 the freed memory
 * could still be read as a rule; here releasing it faulted, on the way out. The
 * early shutdown is left out: the sound manager does one itself, after the
 * channels (0x0046D9E9). */
int mach_release(void);
void mach_reacquire(int n);
static void shim_AIL_shutdown(void) {
    if (g_cur_func != 0x005F9970u) {
        void (WINAPI *real)(void) = (void (WINAPI*)(void))GetProcAddress(GetModuleHandleA("mss32.dll"), "_AIL_shutdown@0");
        int n = mach_release();          /* it waits for its timer thread, which may be in the game's code */
        if (real) real();
        mach_reacquire(n);
    }
    g_esp += 4;
}

/* The game's own exit: logged with where it came from, then the real call. */
static void shim_ExitProcess(void) {
    fprintf(stderr, "[exit] ExitProcess(%u) in sub_%08X, last native call %s\n", ARG(0), g_cur_func, g_cur_import);
    fflush(stderr);
    fflush(stdout);
    ExitProcess(ARG(0));
}

/* The guest CRT installs its own unhandled-exception filter: a lifted
 * address native code cannot call, and it would replace the host's report. */
static void shim_SetUnhandledExceptionFilter(void) { g_eax = 0; g_esp += 4 + 4; }

/* ---- ..\Ja2.ini and ..\Ja2.set in the profile APIs ---------------------- */

static void shim_GetPrivateProfileStringA(void) {
    char buf[MAX_PATH];
    const char* file = map_doc((const char*)(uintptr_t)ARG(5), buf, sizeof buf);
    g_eax = GetPrivateProfileStringA((const char*)(uintptr_t)ARG(0), (const char*)(uintptr_t)ARG(1),
                                     (const char*)(uintptr_t)ARG(2), (char*)(uintptr_t)ARG(3), ARG(4), file);
    if (g_debug_files)
        fprintf(stderr, "[ini] %s [%s] %s = \"%s\" (len %u)\n", file, (char*)(uintptr_t)ARG(0),
                (char*)(uintptr_t)ARG(1), (char*)(uintptr_t)ARG(3), g_eax);
    g_esp += 4 + 6 * 4;
}

static void shim_GetPrivateProfileIntA(void) {
    char buf[MAX_PATH];
    const char* file = map_doc((const char*)(uintptr_t)ARG(3), buf, sizeof buf);
    g_eax = GetPrivateProfileIntA((const char*)(uintptr_t)ARG(0), (const char*)(uintptr_t)ARG(1), ARG(2), file);
    g_esp += 4 + 4 * 4;
}

static void shim_WritePrivateProfileStringA(void) {
    char buf[MAX_PATH];
    const char* file = map_doc((const char*)(uintptr_t)ARG(3), buf, sizeof buf);
    g_eax = WritePrivateProfileStringA((const char*)(uintptr_t)ARG(0), (const char*)(uintptr_t)ARG(1),
                                       (const char*)(uintptr_t)ARG(2), file);
    g_esp += 4 + 4 * 4;
}

/* ---- the CD --------------------------------------------------------------
 * The game looks for its CD at start (GetDriveTypeA on the letter in
 * ..\Ja2.ini, then every drive) and again when a volume call fails: it is the
 * first CD-ROM whose DATA\ holds the five big SLF files. The game folder's own
 * drive answers DRIVE_CDROM and its paths are read from the game folder, so
 * the check passes with no disc. */
static void shim_GetDriveTypeA(void) {
    const char* root = (const char*)(uintptr_t)ARG(0);
    if (root && g_cd_letter && (root[0] & ~0x20) == g_cd_letter && root[1] == ':')
        g_eax = DRIVE_CDROM;
    else g_eax = GetDriveTypeA(root);
    g_esp += 4 + 1 * 4;
}

static void shim_CreateFileA(void) {
    char alt[MAX_PATH];
    const char* p = map_file((const char*)(uintptr_t)ARG(0), alt, sizeof alt);
    g_eax = (uint32_t)(uintptr_t)CreateFileA(p, ARG(1), ARG(2), (LPSECURITY_ATTRIBUTES)(uintptr_t)ARG(3), ARG(4),
                                             ARG(5), (HANDLE)(uintptr_t)ARG(6));
    /* The saves: every file opened for writing, every open that fails, and
     * (while g_debug_files) every redirected one. */
    if ((ARG(1) & GENERIC_WRITE) || g_eax == (uint32_t)-1 || (g_debug_files && p != (const char*)(uintptr_t)ARG(0)))
        fprintf(stderr, "[file] %s %s (disposition %u)%s%lu\n", (ARG(1) & GENERIC_WRITE) ? "write" : "read", p, ARG(4),
                g_eax == (uint32_t)-1 ? ": failed, error " : ": ok ", g_eax == (uint32_t)-1 ? GetLastError() : 0ul);
    g_esp += 4 + 7 * 4;
}

static void shim_FindFirstFileA(void) {
    char alt[MAX_PATH];
    const char* p = map_file((const char*)(uintptr_t)ARG(0), alt, sizeof alt);
    g_eax = (uint32_t)(uintptr_t)FindFirstFileA(p, (WIN32_FIND_DATAA*)(uintptr_t)ARG(1));
    g_esp += 4 + 2 * 4;
}

static void shim_GetFileAttributesA(void) {
    char alt[MAX_PATH];
    const char* p = map_file((const char*)(uintptr_t)ARG(0), alt, sizeof alt);
    g_eax = GetFileAttributesA(p);
    if (g_debug_files && (p[0] && p[1] == ':'))   /* drive-rooted paths only */
        fprintf(stderr, "[attr] %s -> %s : %s\n", (char*)(uintptr_t)ARG(0), p,
                g_eax == 0xFFFFFFFFu ? "missing" : "found");
    g_esp += 4 + 1 * 4;
}

static void shim_GetVolumeInformationA(void) {
    const char* root = (const char*)(uintptr_t)ARG(0);
    g_eax = (uint32_t)GetVolumeInformationA(root, (char*)(uintptr_t)ARG(1), ARG(2), (DWORD*)(uintptr_t)ARG(3),
                                            (DWORD*)(uintptr_t)ARG(4), (DWORD*)(uintptr_t)ARG(5),
                                            (char*)(uintptr_t)ARG(6), ARG(7));
    if (g_debug_files)
        fprintf(stderr, "[vol] \"%s\" -> %s%s%lu\n", root ? root : "(null)", g_eax ? "ok" : "failed, error ",
                g_eax ? "" : "", g_eax ? 0ul : GetLastError());
    g_esp += 4 + 8 * 4;
}

/* ---- the registry --------------------------------------------------------
 * HKCU\Software\Wizardry8\Wizardry8key is what the game makes and reads (its
 * serial storage; the SGP code is shared with Wizardry 8). It is served from
 * ja2.reg beside the host (native32_registry), made on the first run; nothing
 * is written to the real registry. */
static int registry_setup(void) {
    char file[MAX_PATH];
    _snprintf(file, sizeof file - 1, "%s\\ja2.reg", g_host_dir);
    file[sizeof file - 1] = 0;
    if (GetFileAttributesA(file) == INVALID_FILE_ATTRIBUTES) {
        FILE* f = fopen(file, "w");
        if (!f) { fprintf(stderr, "cannot write %s\n", file); return 0; }
        fprintf(f, "REGEDIT4\n\n[HKEY_CURRENT_USER\\Software\\Wizardry8]\n");
        fclose(f);
        printf("  made %s\n", file);
    }
    return native32_registry(file);
}

/* ---- the picture: pcrecomp's presenter ----------------------------------- */
present_hooks present_title = {
    .name = "Jagged Alliance 2", .ini = "ja2_recomp.ini", .section = "display",
    .shape_w = 4, .shape_h = 3,
    /* 640x480 art, painted and rendered, not pixel by pixel: AMD's FSR draws its
     * edges smooth, as on the Mac (mac/port.c). F10 or F12 for the others. */
    .scale = PRESENT_FSR,
};

static uint32_t* g_frame;            /* the last picture, 0x00RRGGBB */
static int g_frame_w, g_frame_h;
static HWND g_game_hwnd;
static unsigned g_frames;

/* By its class (0x00607864): Windows puts windows of its own into the process,
 * and on the hidden desktop of --headless one of them ("UAC Input Indicator")
 * came first, was taken for the game's and got the picture and the keys. */
static BOOL CALLBACK find_game_window(HWND w, LPARAM out) {
    DWORD pid;
    char cls[64] = "";
    GetWindowThreadProcessId(w, &pid);
    GetClassNameA(w, cls, sizeof cls);
    if (pid == GetCurrentProcessId() && IsWindowVisible(w) && !strcmp(cls, "Jagged Alliance 2")) { *(HWND*)out = w; return FALSE; }
    return TRUE;
}

static int mask_shift(uint32_t m) { int s = 0; while (m && !(m & 1)) m >>= 1, s++; return s; }
static int mask_bits(uint32_t m) { int b = 0; m >>= mask_shift(m); while (m & 1) m >>= 1, b++; return b; }
static uint32_t expand(uint32_t v, uint32_t m) {
    int b = mask_bits(m);
    v = (v & m) >> mask_shift(m);
    return b >= 8 ? v >> (b - 8) : (v << (8 - b)) | (v >> (2 * b - 8 > 0 ? 2 * b - 8 : 0));
}

/* Always active. An exclusive full-screen game stops while WM_ACTIVATEAPP
 * says it is not the active application; right for a screen of its own, wrong
 * for one in a window beside others. So ahead of the game's procedure a
 * deactivation is not passed on, and the game is told once that it is active. */
static WNDPROC g_active_proc;
static int g_headless;                /* --headless */
/* --fps N, 0 for no limit. The game's loop has none of its own: in 1999 the
 * display held it back, here it went round 5,500 times a second and took a whole
 * core in the menu. Its own clock is a 10 ms timer, so 100 a second loses nothing;
 * the Mac is paced the same. */
static int g_fps = 100;
static LRESULT CALLBACK active_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_ACTIVATEAPP && !wp) return 0;
    /* The window's size and place are the presenter's (F11, a drag): the
     * game does not see them asked for. */
    if (m == WM_WINDOWPOSCHANGING || m == WM_GETMINMAXINFO || m == WM_SIZING || m == WM_NCCALCSIZE)
        return DefWindowProcA(h, m, wp, lp);
    return CallWindowProcA(g_active_proc, h, m, wp, lp);
}
static void keep_active(HWND w) {
    g_active_proc = (WNDPROC)SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)active_proc);
    PostMessageA(w, WM_ACTIVATEAPP, TRUE, 0);   /* through the game's loop, on its thread */
    if (g_headless) SetActiveWindow(w), SetFocus(w);   /* nobody else will, on the hidden desktop */
}

/* The presenter's thread. Showing a frame (Direct3D's Present) waits for the
 * display when frames come faster than it takes them, and on the game's
 * thread that held the game to the display's rate or worse. So the game's
 * thread only copies the frame (g_frame, under g_pcs) and wakes this thread,
 * which shows the newest. */
static CRITICAL_SECTION g_pcs;
static HANDLE g_pev, g_pthread;
static DWORD WINAPI presenter_thread(void* arg) {
    (void)arg;
    uint32_t* buf = NULL;
    int bw = 0, bh = 0;
    for (;;) {
        WaitForSingleObject(g_pev, INFINITE);
        EnterCriticalSection(&g_pcs);
        HWND hw = g_game_hwnd;
        int w = g_frame_w, h = g_frame_h;
        if (w != bw || h != bh) { free(buf); buf = (uint32_t*)malloc((size_t)w * h * 4); bw = w, bh = h; }
        if (buf && g_frame) memcpy(buf, g_frame, (size_t)w * h * 4);
        LeaveCriticalSection(&g_pcs);
        if (!hw || !buf) continue;
        present_frame f = { buf, w, h, 32, w * 4, NULL, 0, 0 };
        present_show(hw, &f);
    }
    return 0;
}

/* The blit of the back buffer to the primary: copy what it covers into the
 * frame, convert, and show the whole frame. 8-, 16- and 32-bit surfaces; the
 * 8-bit palette comes from the surface's own (IDirectDrawSurface::GetPalette). */
static int take_present(void* surface, int version, const void* src_rect) {
    typedef HRESULT (WINAPI *lock_t)(void*, RECT*, void*, DWORD, HANDLE);
    typedef HRESULT (WINAPI *unlock_t)(void*, RECT*);
    typedef HRESULT (WINAPI *getpal_t)(void*, void**);
    typedef HRESULT (WINAPI *getentries_t)(void*, DWORD, DWORD, DWORD, void*);
    void** vt = *(void***)surface;
    if (!vt) return 0;   /* released while a frame was pending (the game quitting) */
    uint8_t d[0x7C] = { 0 };
    *(DWORD*)d = version >= 4 ? 0x7C : 0x6C;
    /* No DDLOCK_WAIT: the game may hold its own lock on this surface while it
     * pumps messages, and a waiting lock on the same thread never returns. */
    if (((lock_t)vt[25])(surface, NULL, d, 0x10 /* READONLY */ | 0x800 /* NOSYSLOCK */, NULL) < 0) return 0;
    int h = *(int*)(d + 0x08), w = *(int*)(d + 0x0C), pitch = *(int*)(d + 0x10);
    const uint8_t* px = *(const uint8_t**)(d + 0x24);
    uint32_t bits = *(uint32_t*)(d + 0x54), rm = *(uint32_t*)(d + 0x58), gm = *(uint32_t*)(d + 0x5C),
             bm = *(uint32_t*)(d + 0x60);
    if (g_frames++ == 0)
        fprintf(stderr, "[present] %dx%d %ubpp masks %08X %08X %08X\n", w, h, bits, rm, gm, bm);
    if (g_frames <= 3 || (g_frames % 600) == 0) {
        unsigned sum = 0;
        for (int i = 0; i < 256 && i < w; i++) sum += *(const uint16_t*)(px + (size_t)(h / 2) * pitch + 2 * i);
        fprintf(stderr, "[present] frame %u surface %p px %p pitch %d rowsum %08X\n",
                g_frames, surface, (const void*)px, pitch, sum);
    }
    if (bits != 8 && bits != 16 && bits != 32) {
        ((unlock_t)vt[32])(surface, NULL);
        return 0;
    }
    if (!g_pev) { InitializeCriticalSection(&g_pcs); g_pev = CreateEventA(NULL, FALSE, FALSE, NULL); }
    EnterCriticalSection(&g_pcs);
    if (w != g_frame_w || h != g_frame_h) {
        free(g_frame);
        g_frame = (uint32_t*)calloc((size_t)w * h, 4);
        g_frame_w = w, g_frame_h = h;
    }
    RECT r = { 0, 0, w, h };
    if (src_rect) {
        r = *(const RECT*)src_rect;
        if (r.left < 0) r.left = 0;
        if (r.top < 0) r.top = 0;
        if (r.right > w) r.right = w;
        if (r.bottom > h) r.bottom = h;
    }
    if (bits == 8) {
        /* the surface's own palette (IDirectDrawPalette::GetEntries) */
        static uint32_t pal[256];
        void* p = NULL;
        uint8_t e[1024];
        if (((getpal_t)vt[20])(surface, &p) >= 0 && p) {
            void** pv = *(void***)p;
            if (((getentries_t)pv[4])(p, 0, 0, 256, e) >= 0)
                for (int i = 0; i < 256; i++)
                    pal[i] = ((uint32_t)e[4 * i] << 16) | ((uint32_t)e[4 * i + 1] << 8) | e[4 * i + 2];
        }
        for (int y = r.top; y < r.bottom; y++) {
            const uint8_t* row = px + (size_t)y * pitch;
            uint32_t* o = g_frame + (size_t)y * w;
            for (int x = r.left; x < r.right; x++) o[x] = pal[row[x]];
        }
    } else if (bits == 16) {
        /* through a table of all 65536 pixels, made once per format (the
         * masks worked out per pixel cost some 7 ms a frame). */
        static uint32_t* lut;
        static uint32_t lut_rm, lut_gm, lut_bm;
        if (!lut || lut_rm != rm || lut_gm != gm || lut_bm != bm) {
            if (!lut) lut = (uint32_t*)malloc(65536 * 4);
            for (uint32_t v = 0; v < 65536; v++) lut[v] = (expand(v, rm) << 16) | (expand(v, gm) << 8) | expand(v, bm);
            lut_rm = rm, lut_gm = gm, lut_bm = bm;
        }
        for (int y = r.top; y < r.bottom; y++) {
            const uint16_t* s = (const uint16_t*)(px + (size_t)y * pitch);
            uint32_t* o = g_frame + (size_t)y * w;
            for (int x = r.left; x < r.right; x++) o[x] = lut[s[x]];
        }
    } else {
        for (int y = r.top; y < r.bottom; y++) {
            const uint32_t* s = (const uint32_t*)(px + (size_t)y * pitch);
            uint32_t* o = g_frame + (size_t)y * w;
            for (int x = r.left; x < r.right; x++) o[x] = s[x] & 0xFFFFFFu;
        }
    }
    LeaveCriticalSection(&g_pcs);
    ((unlock_t)vt[32])(surface, NULL);
    /* The game may make a new window (its own one per display mode): the
     * presenter follows whichever is the game's now. */
    if (g_game_hwnd && !IsWindow(g_game_hwnd)) g_game_hwnd = NULL, g_active_proc = NULL;
    if (!g_game_hwnd) {
        EnumWindows(find_game_window, (LPARAM)&g_game_hwnd);
        if (g_game_hwnd) fprintf(stderr, "[host] the game's window: %p\n", (void*)g_game_hwnd);
    }
    if (!g_game_hwnd) return 0;
    if (!g_pthread) {
        /* The first frame here: the presenter takes the window over on the
         * window's own thread; from then on its thread shows the frames. */
        present_frame f = { g_frame, w, h, 32, w * 4, NULL, 0, 0 };   /* square pixels */
        present_show(g_game_hwnd, &f);
        g_pthread = CreateThread(NULL, 0, presenter_thread, NULL, 0, NULL);
    } else
        SetEvent(g_pev);
    if (g_present_owns_window && !g_active_proc) keep_active(g_game_hwnd);
    return 1;
}

/* The window. An exclusive full-screen game takes its window to be the whole
 * screen at (0, 0) and reads the pointer in screen pixels. Kept in a window
 * (native32_dd_windowed) and scaled by the presenter, it is told just that:
 * the pointer in frame pixels, the screen and its window the frame's size.
 * Before the presenter has the window (and with --classic) every call is the
 * real one. */
static int ours(HWND w) {
    if (g_classic || !g_present_owns_window || !g_game_hwnd) return 0;
    return !w || w == g_game_hwnd;
}
static int frame_w(void) { return g_frame_w ? g_frame_w : 640; }
static int frame_h(void) { return g_frame_h ? g_frame_h : 480; }

/* A test's input (--control), given to the game's own two hooks on its own
 * thread, between two passes of its loop: that is the only place it reads a
 * button or a key from. Nothing of it goes through Windows, so the real mouse
 * and keyboard are left alone and do not disturb the test. */
typedef struct { int kind; int a, b; } test_input_t;      /* 'm' move, 'd'/'u' left, 'D'/'U' right, 'k'/'K' key */
static test_input_t g_ti[64];
static volatile LONG g_ti_put, g_ti_got, g_test_pointer;
static int g_test_x, g_test_y;
static HOOKPROC g_game_mouse_hook, g_game_key_hook;
static void test_input(void) {
    if (g_ti_got == g_ti_put) return;
    test_input_t e = g_ti[g_ti_got % 64];
    if (e.kind == 'k' || e.kind == 'K') {
        LPARAM l = 1 | (LPARAM)(MapVirtualKeyA(e.a, 0) << 16) | (e.kind == 'K' ? (LPARAM)0xC0000000 : 0);
        if (g_game_key_hook) g_game_key_hook(HC_ACTION, (WPARAM)e.a, l);
    } else {
        g_test_x = e.a, g_test_y = e.b, g_test_pointer = 1;
        MOUSEHOOKSTRUCT m = { { e.a, e.b }, g_game_hwnd, HTCLIENT, 0 };
        WPARAM w = e.kind == 'd' ? WM_LBUTTONDOWN : e.kind == 'u' ? WM_LBUTTONUP : e.kind == 'D' ? WM_RBUTTONDOWN :
                   e.kind == 'U' ? WM_RBUTTONUP : WM_MOUSEMOVE;
        if (g_game_mouse_hook) g_game_mouse_hook(HC_ACTION, w, (LPARAM)&m);
    }
    InterlockedIncrement(&g_ti_got);
}

/* A frame drawn since the last present goes out once per pass of the game's loop. */
static volatile LONG g_peeks;
static void shim_PeekMessageA(void) {
    InterlockedIncrement(&g_peeks);
    if (!g_classic) native32_dd_flush();
    test_input();
    void* msg = (void*)(uintptr_t)ARG(0);
    void* w = (void*)(uintptr_t)ARG(1);
    unsigned lo = ARG(2), hi = ARG(3), rm = ARG(4);
    g_eax = (uint32_t)native32_peek_message(msg, w, lo, hi, rm);   /* other guest threads may run meanwhile */
    g_esp += 4 + 5 * 4;
}

/* The window's X, or Alt+F4. A bug of the game's own, which full screen in 1999
 * had no X: its window procedure shuts everything down on WM_DESTROY (0x00467BE1),
 * and its exit routine (sub_00468000) then does it all once more, drawing on a
 * DirectDraw surface that is gone. So a close only ends the main loop, as Quit in
 * its menu does (its "running" byte, 0x00912704), and the exit routine shuts down
 * once. */
static void shim_DefWindowProcA(void) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    UINT m = ARG(1);
    if (m == WM_CLOSE && h == g_game_hwnd && *(uint8_t*)(uintptr_t)0x00912704u) {
        *(uint8_t*)(uintptr_t)0x00912704u = 0;
        g_eax = 0;
    } else {
        WPARAM w = ARG(2);
        LPARAM l = (LPARAM)ARG(3);
        g_eax = (uint32_t)DefWindowProcA(h, m, w, l);
    }
    g_esp += 4 + 4 * 4;
}

static void shim_GetCursorPos(void) {
    POINT* p = (POINT*)(uintptr_t)ARG(0);
    g_eax = GetCursorPos(p);
    if (g_test_pointer) {
        p->x = g_test_x, p->y = g_test_y, g_eax = 1;
    } else if (g_eax && ours(NULL)) {
        int x, y;
        ScreenToClient(g_game_hwnd, p);
        x = p->x, y = p->y;
        if (present_client_to_frame(g_game_hwnd, &x, &y)) {
            /* Held to the picture while the game has the focus: JA2 scrolls
             * its maps when the pointer is at the screen's edge, which in a
             * window the pointer just runs past. */
            if (GetForegroundWindow() == g_game_hwnd) {
                x = x < 0 ? 0 : x > 639 ? 639 : x;
                y = y < 0 ? 0 : y > 479 ? 479 : y;
                /* The scroll itself (0x0041CFAA) reads the place its WH_MOUSE hook
                 * stored, and asks for the very last pixel; the hook hears
                 * nothing once the pointer has left the window, which is
                 * mostly before that pixel. So it is stored from here then. */
                RECT rc;
                if (GetClientRect(g_game_hwnd, &rc) && !PtInRect(&rc, *p)) {
                    *(uint16_t*)(uintptr_t)0x00918E8Eu = (uint16_t)x;
                    *(uint16_t*)(uintptr_t)0x00918E64u = (uint16_t)y;
                }
            }
            p->x = x, p->y = y;
        }
    }
    g_esp += 4 + 1 * 4;
}

/* JA2 reads mouse buttons through its own WH_MOUSE hook (0x0044D690) and
 * queues each press and release with MOUSEHOOKSTRUCT.pt: desktop pixels,
 * which full-screen they were. Its per-frame position comes from
 * GetCursorPos (frame pixels, above), so a press landed on the button under
 * the cursor, but the release, at the desktop point, missed it: buttons that
 * act on release (the laptop's, its "new mail" box) never fired, while the
 * main menu's, which act on the press, did. The hook gets frame pixels too. */

/* Its WH_KEYBOARD hook eats every key (returns 1), so the presenter's
 * F9-F12 and Alt+Enter never reached the window: they skip the game's hook. */
static LRESULT CALLBACK key_hook_present(int code, WPARAM w, LPARAM l) {
    if (present_menu_open) return CallNextHookEx(NULL, code, w, l);   /* the settings menu's own keys */
    if (code >= 0 && g_game_hwnd) {
        MSG m = { g_game_hwnd, (l & 0x80000000u) ? WM_KEYUP : WM_KEYDOWN, w, l };
        if (l & (1 << 29)) m.message += WM_SYSKEYDOWN - WM_KEYDOWN;
        if (present_takes_message(&m)) return CallNextHookEx(NULL, code, w, l);
    }
    return g_game_key_hook(code, w, l);
}
static LRESULT CALLBACK mouse_hook_frame(int code, WPARAM w, LPARAM l) {
    if (present_menu_open) return CallNextHookEx(NULL, code, w, l);
    if (code >= 0 && l && g_game_hwnd) {
        MOUSEHOOKSTRUCT m = *(MOUSEHOOKSTRUCT*)l;
        POINT p = m.pt;
        int x, y;
        ScreenToClient(g_game_hwnd, &p);
        x = p.x, y = p.y;
        if (present_client_to_frame(g_game_hwnd, &x, &y)) {
            m.pt.x = x, m.pt.y = y;
            return g_game_mouse_hook(code, w, (LPARAM)&m);
        }
    }
    return g_game_mouse_hook(code, w, l);
}

static void shim_SetWindowsHookExA(void) {
    int id = (int)ARG(0);
    HOOKPROC proc = (HOOKPROC)(uintptr_t)ARG(1);
    if (id == WH_MOUSE && proc) {
        g_game_mouse_hook = proc;
        proc = mouse_hook_frame;
    } else if (id == WH_KEYBOARD && proc) {
        g_game_key_hook = proc;
        proc = key_hook_present;
    }
    g_eax = (uint32_t)(uintptr_t)SetWindowsHookExA(id, proc, (HINSTANCE)(uintptr_t)ARG(2), ARG(3));
    g_esp += 4 + 4 * 4;
}

/* The clip is the screen the game thinks it has (its frame): held to the
 * picture in the window. ClipCursor takes screen pixels; the game speaks
 * frame pixels, so a rect goes frame -> client -> screen and back. */
static int frame_to_client(int* x, int* y) {
    /* the inverse of present_client_to_frame, measured from two client points */
    RECT rc;
    GetClientRect(g_game_hwnd, &rc);
    int cx = rc.right / 2, cy = rc.bottom / 2, d = 64;
    int ax = cx, ay = cy, bx = cx + d, by = cy + d;
    present_client_to_frame(g_game_hwnd, &ax, &ay);
    present_client_to_frame(g_game_hwnd, &bx, &by);
    if (bx == ax || by == ay) return 0;
    *x = cx + (*x - ax) * d / (bx - ax);
    *y = cy + (*y - ay) * d / (by - ay);
    return 1;
}

static void shim_ClipCursor(void) {
    RECT* r = (RECT*)(uintptr_t)ARG(0);
    if (ours(NULL) && r) {
        RECT rc, m = *r;
        GetClientRect(g_game_hwnd, &rc);
        int x1 = m.left, y1 = m.top, x2 = m.right, y2 = m.bottom;
        if (frame_to_client(&x1, &y1) && frame_to_client(&x2, &y2)) {
            m.left = x1, m.top = y1, m.right = x2, m.bottom = y2;
            if (m.left < 0) m.left = 0;
            if (m.top < 0) m.top = 0;
            if (m.right > rc.right) m.right = rc.right;
            if (m.bottom > rc.bottom) m.bottom = rc.bottom;
            MapWindowPoints(g_game_hwnd, NULL, (POINT*)&m, 2);   /* client -> screen */
            g_eax = ClipCursor(&m);
            g_esp += 4 + 1 * 4;
            return;
        }
    }
    g_eax = ClipCursor(r);
    g_esp += 4 + 1 * 4;
}

static void shim_GetClipCursor(void) {
    RECT* r = (RECT*)(uintptr_t)ARG(0);
    RECT m;
    RECT* out = r ? r : &m;
    g_eax = GetClipCursor(out);
    if (g_eax && ours(NULL) && r) {
        MapWindowPoints(NULL, g_game_hwnd, (POINT*)out, 2);      /* screen -> client */
        int x1 = out->left, y1 = out->top, x2 = out->right, y2 = out->bottom;
        if (present_client_to_frame(g_game_hwnd, &x1, &y1) && present_client_to_frame(g_game_hwnd, &x2, &y2)) {
            out->left = x1, out->top = y1, out->right = x2, out->bottom = y2;
            if (out->right < out->left) out->right = out->left;
            if (out->bottom < out->top) out->bottom = out->top;
        } else {
            MapWindowPoints(g_game_hwnd, NULL, (POINT*)out, 2);  /* not ours: put it back */
        }
    }
    g_esp += 4 + 1 * 4;
}

static native32_shim_t g_shims[] = {
    { "ExitProcess", shim_ExitProcess },
    { "_AIL_shutdown@0", shim_AIL_shutdown },
    { "GetModuleHandleA", shim_GetModuleHandleA },
    { "GetModuleFileNameA", shim_GetModuleFileNameA },
    { "MessageBoxA", shim_MessageBoxA },
    { "SetUnhandledExceptionFilter", shim_SetUnhandledExceptionFilter },
    /* ..\Ja2.ini and ..\Ja2.set, wherever the game's working directory is */
    { "GetPrivateProfileStringA", shim_GetPrivateProfileStringA },
    { "GetPrivateProfileIntA", shim_GetPrivateProfileIntA },
    { "WritePrivateProfileStringA", shim_WritePrivateProfileStringA },
    /* the CD */
    { "GetDriveTypeA", shim_GetDriveTypeA },
    { "CreateFileA", shim_CreateFileA },
    { "FindFirstFileA", shim_FindFirstFileA },
    { "GetFileAttributesA", shim_GetFileAttributesA },
    { "GetVolumeInformationA", shim_GetVolumeInformationA },
    /* the window, while the presenter shows the game (see "the picture") */
    { "PeekMessageA", shim_PeekMessageA },
    { "GetCursorPos", shim_GetCursorPos },
    { "DefWindowProcA", shim_DefWindowProcA },
    { "ClipCursor", shim_ClipCursor },
    { "GetClipCursor", shim_GetClipCursor },
    { "SetWindowsHookExA", shim_SetWindowsHookExA },
};

/* ---- diagnostics ---------------------------------------------------------- */

void recomp_not_lifted(uint32_t va) {
    fprintf(stderr, "\n[not-lifted] sub_%08X  (called from 0x%08X)\n", va, g_cur_func);
    recomp_dump_trace("not-lifted");
    native32_dump_icalls(8);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 2);
}

static const char* module_of(uint32_t va) {
    if (va >= EXE_BASE && native32_in_guest(EXE_BASE) && va < EXE_BASE + nt_of(EXE_BASE)->OptionalHeader.SizeOfImage)
        return EXE_NAME;
    return "";
}

static char g_crash_buf[8192];
static int g_crash_len;
static void crash_emit(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf(g_crash_buf + g_crash_len, sizeof g_crash_buf - 1 - g_crash_len, fmt, ap);
    va_end(ap);
    if (n > 0) g_crash_len += n;
}

/* The report and the end of the process: a fault in lifted code (the host
 * image), an execute fault anywhere, or whatever no handler took. */
static LONG crash_report(EXCEPTION_POINTERS* ep) {
    static volatile LONG once;
    EXCEPTION_RECORD* r = ep->ExceptionRecord;
    if (InterlockedExchange(&once, 1)) {
        char buf[160];
        int n = _snprintf(buf, sizeof buf, "\n[crash] SECOND fault 0x%08lX at %p while reporting; terminating\n",
                          r->ExceptionCode, r->ExceptionAddress);
        DWORD w;
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), buf, n > 0 ? (DWORD)n : 0, &w, NULL);
        TerminateProcess(GetCurrentProcess(), 3);
    }
    crash_emit("\n=== fault 0x%08lX at 0x%p, thread %lu, t=%lu ===\n", r->ExceptionCode, r->ExceptionAddress,
               GetCurrentThreadId(), GetTickCount());
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
        ULONG_PTR op = r->ExceptionInformation[0];
        uint32_t at = (uint32_t)r->ExceptionInformation[1];
        crash_emit("  %s of 0x%08X %s\n", op == 0 ? "read" : op == 1 ? "write" : "execute", at, module_of(at));
    }
    crash_emit("  in lifted sub_%08X (%s), last native call %s\n", g_cur_func, module_of(g_cur_func),
               g_cur_import);
    if (r->ExceptionCode == EXCEPTION_STACK_OVERFLOW) {
        crash_emit("  stack overflow: esp 0x%p\n", (void*)(uintptr_t)ep->ContextRecord->Esp);
    } else {
        HANDLE proc = GetCurrentProcess(), thr = GetCurrentThread();
        STACKFRAME64 sf;
        CONTEXT ctx = *ep->ContextRecord;
        memset(&sf, 0, sizeof sf);
        sf.AddrPC.Offset = ctx.Eip; sf.AddrPC.Mode = AddrModeFlat;
        sf.AddrFrame.Offset = ctx.Ebp; sf.AddrFrame.Mode = AddrModeFlat;
        sf.AddrStack.Offset = ctx.Esp; sf.AddrStack.Mode = AddrModeFlat;
        SymSetOptions(SymGetOptions() | SYMOPT_LOAD_LINES);
        SymInitialize(proc, NULL, TRUE);
        __try {
            char sym[256] = "";
            DWORD64 disp = 0;
            SYMBOL_INFO* si = (SYMBOL_INFO*)sym;
            si->SizeOfStruct = sizeof(SYMBOL_INFO);
            si->MaxNameLen = sizeof(sym) - sizeof(SYMBOL_INFO);
            if (SymFromAddr(proc, (DWORD64)(uintptr_t)r->ExceptionAddress, &disp, si))
                crash_emit("  faulting instruction in %s+0x%X\n", si->Name, (unsigned)disp);
            IMAGEHLP_LINE64 ln;
            DWORD ld = 0;
            memset(&ln, 0, sizeof ln);
            ln.SizeOfStruct = sizeof ln;
            if (SymGetLineFromAddr64(proc, (DWORD64)(uintptr_t)r->ExceptionAddress, &ld, &ln))
                crash_emit("  at %s:%lu\n", ln.FileName, ln.LineNumber);
            crash_emit("  native stack:\n");
            for (int i = 0; i < 16; i++) {
                if (!StackWalk64(IMAGE_FILE_MACHINE_I386, proc, thr, &sf, &ctx, NULL,
                                 SymFunctionTableAccess64, SymGetModuleBase64, NULL) || !sf.AddrPC.Offset)
                    break;
                char sname[160] = "";
                DWORD64 sd = 0;
                SYMBOL_INFO* si2 = (SYMBOL_INFO*)sname;
                si2->SizeOfStruct = sizeof(SYMBOL_INFO);
                si2->MaxNameLen = sizeof(sname) - sizeof(SYMBOL_INFO);
                if (SymFromAddr(proc, sf.AddrPC.Offset, &sd, si2))
                    crash_emit("    %p  %s+0x%X\n", (void*)(uintptr_t)sf.AddrPC.Offset, si2->Name, (unsigned)sd);
                else
                    crash_emit("    %p\n", (void*)(uintptr_t)sf.AddrPC.Offset);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            crash_emit("  (native stack walk faulted; the rest of the report stands)\n");
        }
    }
    crash_emit("  eax=%08X ecx=%08X edx=%08X ebx=%08X esp=%08X ebp=%08X esi=%08X edi=%08X\n",
               g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi);
    crash_emit("  native: eax=%08X ecx=%08X edx=%08X ebx=%08X esp=%08X ebp=%08X esi=%08X edi=%08X eip=%08X\n",
               (unsigned)ep->ContextRecord->Eax, (unsigned)ep->ContextRecord->Ecx, (unsigned)ep->ContextRecord->Edx,
               (unsigned)ep->ContextRecord->Ebx, (unsigned)ep->ContextRecord->Esp, (unsigned)ep->ContextRecord->Ebp,
               (unsigned)ep->ContextRecord->Esi, (unsigned)ep->ContextRecord->Edi, (unsigned)ep->ContextRecord->Eip);
    crash_emit("last indirect calls (newest first):\n");
    for (int i = 1; i <= 12 && i <= (int)g_icall_trace_idx; i++) {
        uint32_t k = (g_icall_trace_idx - i) & (ICALL_TRACE_SIZE - 1);
        const char* nm = native32_name(g_icall_trace[k]);
        if (!nm) nm = native32_shim_name_by_va(g_icall_trace[k]);
        crash_emit("  0x%08X  from 0x%08X  %s%s\n", g_icall_trace[k], g_icall_from[k], nm ? nm : "",
                   nm ? "" : module_of(g_icall_trace[k]));
    }
    fputs(g_crash_buf, stderr);
    fflush(stderr);
    char path[MAX_PATH];
    _snprintf(path, sizeof path - 1, "%s\\ja2_crash.log", g_host_dir);
    path[sizeof path - 1] = 0;
    HANDLE f = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD w;
        WriteFile(f, g_crash_buf, (DWORD)g_crash_len, &w, NULL);
        CloseHandle(f);
    }
    recomp_trace_flush();
    if (g_installed) {
        char msg[MAX_PATH + 200];
        _snprintf(msg, sizeof msg - 1,
                  "The recompiled game stopped with a fault.\n\nThe report is in\n%s\n\n"
                  "To go back to the original game, run build.ps1 -Restore.", path);
        msg[sizeof msg - 1] = 0;
        MessageBoxA(NULL, msg, "Jagged Alliance 2 (recompiled)", MB_OK | MB_ICONERROR);
    }
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG CALLBACK crash(EXCEPTION_POINTERS* ep) {
    EXCEPTION_RECORD* r = ep->ExceptionRecord;
    if ((r->ExceptionCode & 0xF0000000u) != 0xC0000000u) return EXCEPTION_CONTINUE_SEARCH;
    /* A fault inside a native DLL that is not an execute fault is first-chance:
     * leave it to the DLL's own __try; one nobody handles reaches
     * crash_unhandled. */
    if (!(r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2 &&
          r->ExceptionInformation[0] == 8)) {
        HMODULE fm = NULL;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)r->ExceptionAddress, &fm) && fm && fm != GetModuleHandleA(NULL))
            return EXCEPTION_CONTINUE_SEARCH;
    }
    return crash_report(ep);
}

static LONG WINAPI crash_unhandled(EXCEPTION_POINTERS* ep) { return crash_report(ep); }

/* ---- --shot S FILE: the presenter's last frame, as a .bmp ---------------- */
static DWORD g_shot_s[8];
static char g_shot_file[8][MAX_PATH];
static int g_shots;

static void shot(const char* file) {
    if (g_pev) EnterCriticalSection(&g_pcs);      /* the game's thread may be drawing the next one */
    int w = g_frame_w, h = g_frame_h;
    if (!g_frame || !w || !h) {
        if (g_pev) LeaveCriticalSection(&g_pcs);
        printf("[shot] no frame yet\n");
        return;
    }
    DWORD stride = (w * 3 + 3) & ~3u, size = stride * h;
    uint8_t* out = (uint8_t*)calloc(1, size);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t p = g_frame[(size_t)y * w + x];
            uint8_t* o = out + (size_t)(h - 1 - y) * stride + x * 3;
            o[0] = (uint8_t)p, o[1] = (uint8_t)(p >> 8), o[2] = (uint8_t)(p >> 16);
        }
    LeaveCriticalSection(&g_pcs);
    BITMAPINFOHEADER bh = { sizeof bh, w, h, 1, 24, BI_RGB };
    BITMAPFILEHEADER fh = { 0x4D42, sizeof fh + sizeof bh + size, 0, 0, sizeof fh + sizeof bh };
    FILE* f = fopen(file, "wb");
    if (f) {
        fwrite(&fh, sizeof fh, 1, f);
        fwrite(&bh, sizeof bh, 1, f);
        fwrite(out, size, 1, f);
        fclose(f);
        printf("[shot] frame %dx%d -> %s\n", w, h, file);
    }
    free(out);
}

static DWORD WINAPI shot_thread(LPVOID unused) {
    (void)unused;
    DWORD t0 = GetTickCount();
    for (int i = 0; i < g_shots; i++) {
        DWORD at = t0 + g_shot_s[i] * 1000, now = GetTickCount();
        if (at > now) Sleep(at - now);
        shot(g_shot_file[i]);
    }
    return 0;
}

/* ---- --key S VK / --click S X Y: input sent to the game at S seconds ------ */
static DWORD g_key_s[32], g_key_vk[32];
static int g_key_x[32], g_key_y[32], g_key_click[32];
static int g_keys;

static DWORD WINAPI key_thread(LPVOID unused) {
    (void)unused;
    DWORD t0 = GetTickCount();
    for (int i = 0; i < g_keys; i++) {
        DWORD at = t0 + g_key_s[i] * 1000, now = GetTickCount();
        if (at > now) Sleep(at - now);
        HWND w = g_game_hwnd;
        if (!w) EnumWindows(find_game_window, (LPARAM)&w);
        if (!w) continue;
        if (g_key_click[i]) {
            /* Frame pixels (the game's own 640x480): the real cursor goes to
             * the client point that shows there. The click itself is real
             * input (SendInput): JA2 reads the mouse through its own WH_MOUSE
             * hook, and posted messages never reach a hook. */
            int fx = g_key_x[i], fy = g_key_y[i];
            int cx = fx, cy = fy;
            if (!frame_to_client(&cx, &cy)) {
                RECT rc;
                GetClientRect(w, &rc);
                cx = fx * rc.right / 640;
                cy = fy * rc.bottom / 480;
            }
            POINT p = { cx, cy };
            ClientToScreen(w, &p);
            SetForegroundWindow(w);          /* SendInput goes to the foreground */
            SetCursorPos(p.x, p.y);
            Sleep(120);
            INPUT in;
            memset(&in, 0, sizeof in);
            in.type = INPUT_MOUSE;
            in.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
            SendInput(1, &in, sizeof in);
            Sleep(80);
            in.mi.dwFlags = MOUSEEVENTF_LEFTUP;
            SendInput(1, &in, sizeof in);
            printf("[click] %lu s: (%d, %d) sent at screen (%ld, %ld)\n",
                   g_key_s[i], fx, fy, (long)p.x, (long)p.y);
        } else {
            /* Real input too: the game's own WH_KEYBOARD hook sees the key. */
            SetForegroundWindow(w);
            INPUT in;
            memset(&in, 0, sizeof in);
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = (WORD)g_key_vk[i];
            in.ki.wScan = (WORD)MapVirtualKeyA(g_key_vk[i], 0);
            SendInput(1, &in, sizeof in);
            Sleep(80);
            in.ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(1, &in, sizeof in);
            printf("[key] %lu s: vk %02lX\n", g_key_s[i], g_key_vk[i]);
        }
    }
    return 0;
}

/* ---- --control FILE: a test drives the running game by adding lines to it ---
 * "move X Y", "click X Y", "rclick X Y" in the game's 640x480 pixels, "key VK",
 * "wait MS", "shot FILE.bmp", "profile N" (N seconds, from now),
 * "post VK" (a key to the window, for the presenter's own keys and its menu),
 * "trace 1" (--native-trace, from now; "trace 0" ends it), "close" (the window's X), "quit". */
static char g_control[MAX_PATH];
static void ti_put(int kind, int a, int b) {
    while (g_ti_put - g_ti_got >= 64) Sleep(5);
    test_input_t e = { kind, a, b };
    g_ti[g_ti_put % 64] = e;
    InterlockedIncrement(&g_ti_put);
    for (int i = 0; i < 400 && g_ti_got != g_ti_put; i++) Sleep(5);   /* taken, or the game is busy loading */
}
static DWORD WINAPI prof_thread(LPVOID unused);
static DWORD g_prof_s, g_prof_n;
static DWORD WINAPI control_thread(LPVOID unused) {
    (void)unused;
    static char line[1024];
    long pos = 0;
    for (;; Sleep(50)) {
        FILE* f = _fsopen(g_control, "rb", _SH_DENYNO);
        if (!f) continue;
        fseek(f, pos, SEEK_SET);
        while (fgets(line, sizeof line, f) && strchr(line, '\n')) {
            int x, y;
            pos = ftell(f);
            line[strcspn(line, "\r\n")] = 0;
            printf("[control] %s\n", line);
            if (sscanf(line, "move %d %d", &x, &y) == 2) ti_put('m', x, y);
            else if (sscanf(line, "click %d %d", &x, &y) == 2 || sscanf(line, "rclick %d %d", &x, &y) == 2) {
                int right = line[0] == 'r';
                ti_put('m', x, y), Sleep(150);         /* the button under the pointer is found once a frame */
                ti_put(right ? 'D' : 'd', x, y), Sleep(100);
                ti_put(right ? 'U' : 'u', x, y);
            } else if (!strncmp(line, "key ", 4)) {
                x = (int)strtol(line + 4, NULL, 0);
                ti_put('k', x, 0), Sleep(80), ti_put('K', x, 0);
            } else if (!strncmp(line, "wait ", 5)) Sleep(strtoul(line + 5, NULL, 0));
            else if (!strncmp(line, "shot ", 5)) shot(line + 5);
            else if (!strncmp(line, "profile ", 8)) g_prof_s = 0, g_prof_n = strtoul(line + 8, NULL, 0), prof_thread(NULL);
            else if (!strncmp(line, "post ", 5)) {
                CURSORINFO ci = { sizeof ci };
                x = (int)strtol(line + 5, NULL, 0);
                PostMessageA(g_game_hwnd, WM_KEYDOWN, x, 1), PostMessageA(g_game_hwnd, WM_KEYUP, x, 0xC0000001);
                Sleep(300);
                GetCursorInfo(&ci);
                printf("[post] vk %02X: menu %s, Windows' pointer %s\n", x, present_menu_open ? "open" : "closed", ci.flags & CURSOR_SHOWING ? "shown" : "hidden");
            } else if (sscanf(line, "trace %d", &x) == 1) native32_trace_native = x;
            else if (!strcmp(line, "close")) PostMessageA(g_game_hwnd, WM_CLOSE, 0, 0);
            else if (!strcmp(line, "quit")) ExitProcess(0);
        }
        fclose(f);
    }
}

/* This program's sound off (--headless) or on, in Windows' mixer. Windows
 * remembers it from the last run, so every run says it. */
static void session_mute(int on) {
    static const GUID enum_c = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
    static const GUID enum_i = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
    static const GUID mgr_i = { 0xBFA971F1, 0x4D5E, 0x40BB, { 0x93, 0x5E, 0x96, 0x70, 0x39, 0xBF, 0xBE, 0xE4 } };
    IMMDeviceEnumerator* en = NULL;
    IMMDevice* dev = NULL;
    IAudioSessionManager* mgr = NULL;
    ISimpleAudioVolume* v = NULL;
    HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (SUCCEEDED(CoCreateInstance(&enum_c, NULL, CLSCTX_ALL, &enum_i, (void**)&en)) &&
        SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eConsole, &dev)) &&
        SUCCEEDED(IMMDevice_Activate(dev, &mgr_i, CLSCTX_ALL, NULL, (void**)&mgr)) &&
        SUCCEEDED(IAudioSessionManager_GetSimpleAudioVolume(mgr, NULL, 0, &v)))
        ISimpleAudioVolume_SetMute(v, on, NULL);
    if (v) ISimpleAudioVolume_Release(v);
    if (mgr) IAudioSessionManager_Release(mgr);
    if (dev) IMMDevice_Release(dev);
    if (en) IMMDeviceEnumerator_Release(en);
    if (SUCCEEDED(co)) CoUninitialize();
}

/* --headless: the game's window goes to a desktop nobody sees, and its sound is
 * off. The program starts itself again there and waits; the job ends the game
 * when this process is ended. Returns -1 in the program itself. */
#define STARTED_ENV "JA2_STARTED"
static int starter(void) {
    char v[8], me[MAX_PATH], desk[64];
    if (!g_headless || GetEnvironmentVariableA(STARTED_ENV, v, sizeof v)) return -1;
    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    _snprintf(desk, sizeof desk, "ja2_%lu", GetCurrentProcessId());
    if (!CreateDesktopA(desk, NULL, NULL, 0, GENERIC_ALL, NULL)) {
        fprintf(stderr, "no hidden desktop (%lu)\n", GetLastError());
        return 1;
    }
    si.lpDesktop = desk;
    HANDLE job = CreateJobObjectA(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = { 0 };
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
    GetModuleFileNameA(NULL, me, MAX_PATH);
    SetEnvironmentVariableA(STARTED_ENV, "1");
    if (!CreateProcessA(me, GetCommandLineA(), NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "cannot start the game (%lu)\n", GetLastError());
        return 1;
    }
    AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    return (int)code;
}

/* ---- --profile S N: where the game thread is, sampled each ms for N s ----- */
/* what the whole program has used of the processor, in ms */
static double cpu_ms(void) {
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    return (((uint64_t)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((uint64_t)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 1e4;
}
typedef struct { uint32_t key; const char* imp; unsigned n; } prof_t;
static int prof_cmp(const void* a, const void* b) { return (int)((const prof_t*)b)->n - (int)((const prof_t*)a)->n; }
static DWORD WINAPI prof_thread(LPVOID unused) {
    (void)unused;
    enum { N = 4096 };
    static prof_t fn[N], im[256];
    int nf = 0, ni = 0;
    memset(fn, 0, sizeof fn), memset(im, 0, sizeof im);
    unsigned total = 0, frames0;
    LONG peeks0;
    timeBeginPeriod(1);
    Sleep(g_prof_s * 1000);
    frames0 = g_frames;
    peeks0 = g_peeks;
    double cpu0 = cpu_ms();
    DWORD end = GetTickCount() + g_prof_n * 1000;
    while (GetTickCount() < end) {
        uint32_t f = g_cur_func;
        const char* i = g_cur_import;
        int k;
        for (k = 0; k < nf && fn[k].key != f; k++) {}
        if (k == nf && nf < N) fn[nf++].key = f;
        if (k < N) fn[k].n++;
        for (k = 0; k < ni && im[k].imp != i; k++) {}
        if (k == ni && ni < 256) im[ni++].imp = i;
        if (k < 256) im[k].n++;
        total++;
        Sleep(1);
    }
    qsort(fn, nf, sizeof *fn, prof_cmp);
    qsort(im, ni, sizeof *im, prof_cmp);
    fprintf(stderr, "\n[profile] %lu s from %lu s: %u samples, %u frames presented (%.1f/s)\n", g_prof_n, g_prof_s,
            total, g_frames - frames0, (g_frames - frames0) / (double)g_prof_n);
    fprintf(stderr, "  processor: %.1f%% of one core\n", (cpu_ms() - cpu0) / (g_prof_n * 10.0));
    fprintf(stderr, "  PeekMessageA: %.1f/s\n", (g_peeks - peeks0) / (double)g_prof_n);
    for (int k = 0; k < nf && k < 20; k++)
        fprintf(stderr, "  %5.1f%%  sub_%08X\n", 100.0 * fn[k].n / total, fn[k].key);
    fprintf(stderr, "  last native call:\n");
    for (int k = 0; k < ni && k < 12; k++)
        fprintf(stderr, "  %5.1f%%  %s\n", 100.0 * im[k].n / total, im[k].imp ? im[k].imp : "?");
    return 0;
}

static DWORD WINAPI watchdog(LPVOID unused) {
    (void)unused;
    Sleep(g_watchdog_s * 1000);
    fprintf(stderr, "\n[watchdog] %lu s: in sub_%08X (%s), last native call %s, %u indirect calls, %u frames\n",
            g_watchdog_s, g_cur_func, module_of(g_cur_func), g_cur_import, g_icall_count, g_frames);
    native32_dump_icalls(8);
    recomp_trace_flush();
    fflush(stderr);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 4);
    return 0;
}

recomp_func_t recomp_lookup_manual(uint32_t va) {
    (void)va;
    return NULL;
}

/* ---- the log ---------------------------------------------------------------
 * A Windows-subsystem program has no console. Started from a terminal with
 * its output redirected it writes there; started from a console it attaches
 * to that one; otherwise (GOG, Explorer) to ja2_recomp.log. */
static int std_ok(DWORD which) {
    HANDLE h = GetStdHandle(which);
    return h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
}
static void log_setup(void) {
    if (std_ok(STD_ERROR_HANDLE) || std_ok(STD_OUTPUT_HANDLE)) {
        /* redirected: the CRT took the handles at start-up */
    } else if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
    } else {
        char path[MAX_PATH];
        _snprintf(path, sizeof path - 1, "%s\\ja2_recomp.log", g_host_dir);
        path[sizeof path - 1] = 0;
        freopen(path, "w", stdout);
        _dup2(_fileno(stdout), _fileno(stderr));
    }
    setvbuf(stderr, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);
}

/* The guest's command line: its exe, then each argument the host did not
 * take, quoted as it came. */
static void cmdline_add(const char* a) {
    size_t n = strlen(g_guest_cmdline);
    int q = !*a || strpbrk(a, " \t") != NULL;
    _snprintf(g_guest_cmdline + n, sizeof g_guest_cmdline - 1 - n, q ? " \"%s\"" : " %s", a);
}

static void usage(void) {
    printf("usage: ja2 [--run] [--game DIR] [--rebased DIR] [--watchdog S] [--shot S FILE.bmp]\n"
           "           [--key S VK] [--click S X Y] [--profile S N] [--classic] [--fps N]\n"
           "           [--control FILE] [--headless]\n"
           "           [--native] [--lift-range LO HI]...   (bisecting a lift bug)\n"
           "           [--native-trace] [--callbacks] [-- GAME ARGS...]\n"
           "Installed (ja2.recomp.img beside it) it runs the game at once; the game's own\n"
           "options (/NOSOUND) pass through.\n");
    recomp_trace_help();
}

#define GAME_STACK (64u << 20)          /* the game thread's stack reserve */
static int g_run;
static DWORD WINAPI game_thread(LPVOID unused);

int main(int argc, char** argv) {
    const char* game = NULL;
    const char* rebased = NULL;
    GetModuleFileNameA(NULL, g_host_dir, MAX_PATH);
    { char* s = strrchr(g_host_dir, '\\'); if (s) *s = 0; }
    log_setup();
    present_load_settings();   /* the ini beside the program; the command line wins */

    /* Installed: the image beside the host, the host's folder is the game's. */
    char beside[MAX_PATH];
    _snprintf(beside, sizeof beside - 1, "%s\\%s", g_host_dir, IMAGE_NAME);
    beside[sizeof beside - 1] = 0;
    g_installed = file_exists(beside);
    g_run = g_installed;

    int passthrough = 0;
    char extra[16][MAX_PATH];
    int nextra = 0;
    for (int i = 1; i < argc; i++) {
        if (passthrough) { if (nextra < 16) strcpy_s(extra[nextra++], MAX_PATH, argv[i]); continue; }
        int n = recomp_trace_arg(argc, argv, i);
        if (n) { i += n - 1; continue; }
        if (present_arg(argc, argv, &i)) continue;   /* --fullscreen, --windowed, --vsync 0|1, ... */
        if (!strcmp(argv[i], "--")) passthrough = 1;
        else if (!strcmp(argv[i], "--run")) g_run = 1;
        else if (!strcmp(argv[i], "--dry-run")) g_run = 0;
        else if (!strcmp(argv[i], "--classic")) g_classic = 1;
        else if (!strcmp(argv[i], "--game") && i + 1 < argc) game = argv[++i];
        else if (!strcmp(argv[i], "--rebased") && i + 1 < argc) rebased = argv[++i];
        else if (!strcmp(argv[i], "--watchdog") && i + 1 < argc) g_watchdog_s = strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--shot") && i + 2 < argc && g_shots < 8) {
            g_shot_s[g_shots] = strtoul(argv[++i], NULL, 0);
            GetFullPathNameA(argv[++i], MAX_PATH, g_shot_file[g_shots++], NULL);
        }
        else if (!strcmp(argv[i], "--key") && i + 2 < argc && g_keys < 32) {
            g_key_s[g_keys] = strtoul(argv[++i], NULL, 0);
            g_key_vk[g_keys++] = strtoul(argv[++i], NULL, 0);
        }
        else if (!strcmp(argv[i], "--click") && i + 3 < argc && g_keys < 32) {
            g_key_s[g_keys] = strtoul(argv[++i], NULL, 0);
            g_key_x[g_keys] = atoi(argv[++i]);
            g_key_y[g_keys] = atoi(argv[++i]);
            g_key_click[g_keys++] = 1;
        }
        else if (!strcmp(argv[i], "--profile") && i + 2 < argc) {
            g_prof_s = strtoul(argv[++i], NULL, 0);
            g_prof_n = strtoul(argv[++i], NULL, 0);
        }
        else if (!strcmp(argv[i], "--control") && i + 1 < argc) GetFullPathNameA(argv[++i], MAX_PATH, g_control, NULL);
        else if (!strcmp(argv[i], "--headless")) g_headless = 1;
        else if (!strcmp(argv[i], "--fps") && i + 1 < argc) g_fps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--native")) g_native = 1;
        else if (!strcmp(argv[i], "--lift-range") && i + 2 < argc && g_lift_n < 16) {
            g_native = 1;
            g_lift_lo[g_lift_n] = strtoul(argv[++i], NULL, 16);
            g_lift_hi[g_lift_n++] = strtoul(argv[++i], NULL, 16);
        }
        else if (!strcmp(argv[i], "--native-trace")) native32_trace_native = 1;
        else if (!strcmp(argv[i], "--callbacks")) native32_trace_callbacks = 1;
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) { usage(); return 0; }
        else if (g_installed || argv[i][0] != '-') {
            if (nextra < 16) strcpy_s(extra[nextra++], MAX_PATH, argv[i]);   /* the game's own option */
        }
        else { usage(); return 1; }
    }
    if (g_run) {
        int code = starter();
        if (code >= 0) return code;
        session_mute(g_headless);
    }
    if (g_installed) {
        strcpy_s(g_game_dir, sizeof g_game_dir, g_host_dir);
        strcpy_s(g_image, sizeof g_image, beside);
    } else {
        GetFullPathNameA(game ? game : "game", MAX_PATH, g_game_dir, NULL);
        char p[MAX_PATH];
        _snprintf(p, sizeof p - 1, "%s\\%s", rebased ? rebased : "work\\rebased", EXE_NAME);
        p[sizeof p - 1] = 0;
        GetFullPathNameA(p, MAX_PATH, g_image, NULL);
    }
    if (game && g_installed) GetFullPathNameA(game, MAX_PATH, g_game_dir, NULL);
    _snprintf(g_guest_cmdline, sizeof g_guest_cmdline - 1, "\"%s\\%s\"", g_game_dir, EXE_NAME);
    for (int i = 0; i < nextra; i++) cmdline_add(extra[i]);

    /* The "CD": the game folder's own drive letter. */
    g_cd_letter = (char)toupper(g_game_dir[0] & 0xFF);
    if (g_game_dir[1] != ':') g_cd_letter = 0;

    /* The game's span reserved before anything else is placed there. */
    if (!native32_hold_image(g_image, EXE_BASE))
        fprintf(stderr, "warning: could not reserve the game's address range; running without\n");
    /* The lifted code runs on a thread with a large stack (the host links a
     * small /STACK, so that its main stack fits below 0x00400000). */
    HANDLE t = CreateThread(NULL, GAME_STACK, game_thread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!t) { fprintf(stderr, "cannot start the game thread (%lu)\n", GetLastError()); return 1; }
    WaitForSingleObject(t, INFINITE);
    DWORD code = 1;
    GetExitCodeThread(t, &code);
    fprintf(stderr, "[host] pid %lu: the game thread ended, %lu\n", GetCurrentProcessId(), code);
    return (int)code;
}

static void fatal(const char* fmt, const char* arg) {
    char msg[1024];
    _snprintf(msg, sizeof msg - 1, fmt, arg);
    msg[sizeof msg - 1] = 0;
    fprintf(stderr, "%s\n", msg);
    if (g_installed) MessageBoxA(NULL, msg, "Jagged Alliance 2 (recompiled)", MB_OK | MB_ICONERROR);
}

static DWORD WINAPI game_thread(LPVOID unused) {
    (void)unused;
    present_dpi_aware();
    native32_init();
    if (!g_classic) {
        native32_on_present_take(take_present);
        native32_dd_fps(g_fps);
        native32_dd_windowed();   /* full-screen DirectDraw kept in the window */
    }
    native32_set_command_line(g_guest_cmdline);
    AddVectoredExceptionHandler(0, crash);
    SetUnhandledExceptionFilter(crash_unhandled);
    printf("Jagged Alliance 2 recomp host%s\n  lifted functions in dispatch: %u\n"
           "  game %s\n  image %s\n  command line %s\n",
           g_installed ? " (installed)" : "", recomp_dispatch_count, g_game_dir, g_image, g_guest_cmdline);
    if (!registry_setup()) { fprintf(stderr, "no registry file\n"); return 1; }
    printf("  CD: %c: is %s (the game folder's own drive)\n", g_cd_letter ? g_cd_letter : '?', g_game_dir);

    /* The system's ddraw.dll first: the game folder's is GOG's DDrawCompat,
     * which the recompiled game does not want (native32 wraps the system's).
     * A bare LoadLibraryA("ddraw.dll") later returns the module already
     * loaded under that name, whichever folder it came from. */
    {
        char sys[MAX_PATH], path[MAX_PATH];
        GetSystemDirectoryA(sys, sizeof sys);
        _snprintf(path, sizeof path - 1, "%s\\ddraw.dll", sys);
        path[sizeof path - 1] = 0;
        if (LoadLibraryA(path))
            printf("  ddraw: the system's, from %s\n", path);
        else
            printf("  ddraw: the system's could not be loaded (%lu); the game folder's will be\n", GetLastError());
    }

    /* mss32.dll and Smackw32.dll (and the providers Miles loads) come from
     * the game folder. */
    SetDllDirectoryA(g_game_dir);

    uint32_t span = native32_map(g_image, EXE_BASE);
    if (!span) { fatal("cannot map the game's image %s", g_image); return 1; }
    printf("  mapped %-14s 0x%08X-0x%08X\n", EXE_NAME, EXE_BASE, EXE_BASE + span);
    int missing = native32_bind(EXE_BASE, g_shims, (int)(sizeof g_shims / sizeof g_shims[0]));
    printf("  imports: %d unresolved\n", missing);
    if (g_native) {
        native32_set_native(EXE_BASE);
        if (g_lift_n) {
            uint32_t* vas = (uint32_t*)malloc(recomp_dispatch_count * sizeof *vas);
            int n = 0;
            for (uint32_t k = 0; k < recomp_dispatch_count; k++)
                for (int r = 0; r < g_lift_n; r++)
                    if (recomp_dispatch_table[k].address >= g_lift_lo[r] && recomp_dispatch_table[k].address < g_lift_hi[r]) {
                        vas[n++] = recomp_dispatch_table[k].address;
                        break;
                    }
            int got = native32_lift_in_native(vas, n);
            printf("  native exe, %d of %d functions in the ranges lifted\n", got, n);
            free(vas);
        } else {
            printf("  native exe: the original machine code runs, nothing lifted\n");
        }
    }
    if (missing && g_installed)
        fatal("%s: some of the game's DLLs were not found (mss32.dll and Smackw32.dll belong beside it)", EXE_NAME);

    uint32_t entry = EXE_BASE + nt_of(EXE_BASE)->OptionalHeader.AddressOfEntryPoint;
    if (!g_run) {
        printf("\n(dry run: mapped and bound; --run enters 0x%08X)\n", entry);
        return missing ? 1 : 0;
    }
    if (!SetCurrentDirectoryA(g_game_dir)) { fatal("cannot enter the game folder %s", g_game_dir); return 1; }
    if (g_watchdog_s) CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
    if (g_shots) CloseHandle(CreateThread(NULL, 0, shot_thread, NULL, 0, NULL));
    if (g_control[0]) CloseHandle(CreateThread(NULL, 0, control_thread, NULL, 0, NULL));
    if (g_keys) CloseHandle(CreateThread(NULL, 0, key_thread, NULL, 0, NULL));
    if (g_prof_n) CloseHandle(CreateThread(NULL, 0, prof_thread, NULL, 0, NULL));
    printf("  entering 0x%08X\n\n", entry);
    native32_call_guest(entry, 0, NULL);
    printf("\nentry returned eax=%08X\n", g_eax);
    return (DWORD)g_eax;
}

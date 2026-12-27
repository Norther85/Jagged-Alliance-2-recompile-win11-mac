/*
 * Jagged Alliance 2, natively on macOS (and Linux): the port's whole host, on
 * pcrecomp's win32hle (runtime/win32hle/apphost.h). Made by
 * tools/macport/macport.py init; pcrecomp/docs/MACOS.md says what goes here.
 *
 * C:\ is the game's folder (--game).
 */
#include <stdlib.h>
#include "apphost.h"

/* The CD. The game looks for a CD-ROM drive whose DATA\ holds its five big
 * archives (sub_00405460, sub_0051FE50) and checks now and then that it is
 * still in (sub_00405760). GOG's copy keeps the five in the game's own folder,
 * so C: says it is a CD-ROM, as the Windows host does. */
static void p_GetDriveTypeA(void) {
    const char *root = ASTR(0);
    char letter = root && root[0] && root[1] == ':' ? (char)(root[0] & ~0x20) : 'C';   /* NULL: the drive we are on */
    RET(letter == 'C' ? 5u /* DRIVE_CDROM */ : 1u /* DRIVE_NO_ROOT_DIR */, 1);
}
static const win32hle_shim shims[] = { { "GetDriveTypeA", p_GetDriveTypeA }, { NULL, NULL } };

/* No registry: the one key the exe names, HKCU\Software\Wizardry8, it makes
 * itself (docs/plan.md). */

static const apphost_game game = {
    .title = "Jagged Alliance 2",
    .id = "ja2",
    .exe = "ja2.exe",
    .shims = shims,
    /* 640x480 art, painted and rendered, not pixel by pixel: AMD's FSR draws its
     * outlines and small letters smooth at the window's size. F12 has the others. */
    .scale = "fsr",
};

int main(int argc, char **argv) { return apphost_main(&game, argc, argv); }

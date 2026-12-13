// kestrel64-sdk — boot logo entry for crt0: the 3D variant (LOGO3D / -DK64_LOGO_3D=ON).
#include <k64/k64.h>
#include <k64/logo.h>

void k64_logo_play(void) { k64_logo3d_play(); }

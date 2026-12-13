// Demo 00 (3D): the Kestrel64 3D boot logo on a loop (the scene ROMs built with LOGO3D play
// before main()). Built with NO_LOGO and the logo object linked in, so it runs regardless of
// K64_LOGO.
#include <k64/k64.h>
#include <k64/logo.h>

int main(void) {
  for (;;) k64_logo3d_play();
}

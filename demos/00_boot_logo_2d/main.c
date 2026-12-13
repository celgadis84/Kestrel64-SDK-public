// Demo 00 (2D): the Kestrel64 2D boot logo on a loop (the default logo every ROM plays before
// main()): a k2d microcode showcase in a few KB of ROM. Built with NO_LOGO and the logo object
// linked in, so it runs regardless of K64_LOGO.
#include <k64/k64.h>
#include <k64/logo.h>

int main(void) {
  for (;;) k64_logo2d_play();
}

// Demo 39 — debug output: k64_debugf (IS-Viewer + flashcart USB), K64_ASSERT, USB link (k64/usb.h).
// Without a USB cart (emulators, retail) the lines go to the IS-Viewer port only; on a
// SummerCart64 / 64drive they also reach the PC: run `python tools/k64usb.py COMx`.
// Prints a handful of lines and "[39_usbdebug] PASS", then idles.
#include <k64/k64.h>

int main(void) {
  k64_usb_cart_t c = k64_usb_init();
  k64_debugf("[39_usbdebug] usb cart: %s (%d)\n", k64_usb_cart_name(), (int)c);
  for (u32 i = 0; i < 3; i++) k64_debugf("[39_usbdebug] line %u hex %08X float %.2f\n", i, 0xC0DE0000u + i, 1.5f * (float)i);
  if (c) {
    static const u8 blob[5] = { 1, 2, 3, 4, 5 };
    bool ok = k64_usb_write(K64_USB_BINARY, blob, sizeof blob);
    k64_debugf("[39_usbdebug] binary frame sent: %d\n", (int)ok);
    k64_debugf("[39_usbdebug] host packet pending: %d\n", (int)k64_usb_poll());
  }
  K64_ASSERT(k64_snprintf(NULL, 0, "%d", 123) == 3);     // passes: nothing printed
  k64_debugf("[39_usbdebug] PASS\n");
  for (;;) {}
}

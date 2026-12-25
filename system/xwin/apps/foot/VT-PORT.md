# foot VT engine on EwokOS

Source: [dnkl/foot](https://codeberg.org/dnkl/foot/src/commit/48bd13b4146401faef625d9bb19e3c2a70270210),
commit `48bd13b4146401faef625d9bb19e3c2a70270210`, MIT (see LICENSE).

- `vt.inc` ports the byte state machine, parameter collector, dispatcher and
  UTF-8 decoder from `vt.c` and the parser fields in `terminal.h`. It runs
  directly on arbitrarily chunked PTY reads. The C++ port uses fixed arrays,
  caps numeric values at 65535, drops commands with too many parameters and
  substitutes malformed UTF-8. OSC, DCS and APC payloads are discarded.
- `FootGrid.h` adapts the VT actions and selected `csi.c` handlers to the
  existing EwokOS cell operations. It includes the DEC graphic character
  table from `terminal.c` and 16 default ANSI colours from `foot.ini`.
  It supports REP, tab stops, DECALN, keypad and cursor application modes,
  insertion, relative origin, bracketed paste, scrolling margins, alternate
  screen and indexed and RGB SGR using semicolons or colons. The renderer
  supports bold, inverse and a single underline. One combining mark per
  base character is supported. Graphics protocols and terminal query replies
  are not implemented.
- Build the NSH widget bridge with `EW_FOOT` to instantiate FootGrid instead
  of TerminalGrid for each tab. The legacy parser never processes the bytes
  in that build. Both backends share the EwokOS PTY, cell grid, selection,
  scrollback, viewport sizing and Wayland rendering layers. This is a source
  port of the terminal engine, not the Linux frontend or foot server.

Run `sh system/xwin/apps/foot/tests/run-vt.sh` for the VT-specific fixtures and
the existing P26 grid regression with both backends under ASan and UBSan.

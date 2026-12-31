/* quake_window.ld - where Quake 2's own variables live, over a megabyte of them: 2 MB of the data bus right below
 * DOOM's window (lib/doom/doom_window.ld, which says how it works), with nothing behind them until the game is opened.
 * Everything that lib/quake2 is built of has its variables here, so none of it may be touched before that. */
MEMORY
{
  quake_window_seg (RW) : org = 0x3D500000, len = 0x200000
}
SECTIONS
{
  .quake_window.data :
  {
    _quake_data_start = ABSOLUTE(.);
    *quake2/*.c.o(.data .data.* .sdata .sdata.* .sdata2 .sdata2.*)
    . = ALIGN(32);
    _quake_data_end = ABSOLUTE(.);
  } > quake_window_seg
  .quake_window.bss (NOLOAD) :
  {
    _quake_bss_start = ABSOLUTE(.);
    *quake2/*.c.o(.bss .bss.* .sbss .sbss.* COMMON)
    . = ALIGN(32);
    _quake_bss_end = ABSOLUTE(.);
  } > quake_window_seg
}

/* doom_window.ld - where DOOM's own variables live (doom_window.h). The engine (doom_port.c, which builds
 * PureDOOM.h) has about 330 KB of them, and 190 KB more that it never touches here. In the internal RAM,
 * where a build puts variables, there is no room for a tenth of that, so they get addresses of their own:
 * 1 MB of the data bus just below the PSRAM's 0x3D800000, which nothing else in the firmware uses
 * (spi_flash_mmap keeps to the first 16 MB of the bus, 0x3C000000..0x3CFFFFFF). There is no memory behind
 * them until doom_window_open() maps some in, and never any behind the last two:
 *   events       the engine's queue of keys, room for 4,096: a tic makes a few and empties it (doom_port.c
 *                tic()), so the first 4 KB do
 *   vol_lookup   its mixer's table (doom_fast.c)
 *
 * Their starting values cannot be loaded there at power-on, so tools/doom_build.py moves them, after the
 * link, into doom_data_image (doom_window.c), in the flash, and the image never knows of these addresses.
 * This script goes before the core's own -T scripts: the first to name a section has it. */
MEMORY
{
  doom_window_seg (RW) : org = 0x3D700000, len = 0x100000
}
SECTIONS
{
  .doom_window.data :
  {
    _doom_data_start = ABSOLUTE(.);
    /* DOOM reads past the end of its tangents (a wall seen at a very flat angle), and has its sines there */
    *doom_port.c.o(.data.finetangent)
    *doom_port.c.o(.data.finesine)
    ASSERT(finesine == finetangent + 4 * 4096, "doom_window.ld: DOOM's sines are to follow its tangents");
    *doom_port.c.o(.data .data.* .sdata .sdata.* .sdata2 .sdata2.*)
    . = ALIGN(32);
    _doom_data_end = ABSOLUTE(.);
  } > doom_window_seg
  .doom_window.bss (NOLOAD) :
  {
    _doom_bss_start = ABSOLUTE(.);
    /* all but the two below: their names cut in two by the first letter that differs */
    *doom_port.c.o(.bss .bss.[!ev]* .bss.e[!v]* .bss.ev[!e]* .bss.eve[!n]* .bss.even[!t]* .bss.event[!s]*
                   .bss.v[!o]* .bss.vo[!l]* .bss.vol[!_]* .sbss .sbss.* COMMON)
    . = ALIGN(32);
    _doom_bss_end = ABSOLUTE(.) + 4096;
    *doom_port.c.o(.bss.events)
    *doom_port.c.o(.bss.vol_lookup)
    _doom_rest = .;
    *doom_port.c.o(.bss.*)
    ASSERT(. == _doom_rest, "doom_window.ld: a variable of DOOM's would have no memory behind it");
  } > doom_window_seg
}

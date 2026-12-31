/**
 * opus_enc_pitch.c - the one function of celt/pitch.c the encoder asks for (opus_enc_float.h), in floats. The file's
 * other three are not called: their names are out of the decoder's way, the linker leaves them out.
 */
#define pitch_downsample opus_enc_unused_1
#define pitch_search     opus_enc_unused_2
#define remove_doubling  opus_enc_unused_3
#include "pitch.c"

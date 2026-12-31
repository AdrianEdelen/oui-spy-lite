# Opus's encoder

Xiph's Opus 1.6.1 (opus-codec.org), its encoder for a voice alone: with it the Recon's own microphone goes out over TALK
as the phone and Mac apps' do (`lib/recon_shell/src/talk_opus.h`), and whatever plays theirs plays it.

- `src/opus/silk`: Xiph's files, not changed, the same bytes as the app's copy in
  `app/native/opus_codec/third_party/opus`; only those the encoder needs and the decoder does not. The ones both need are
  in `lib/opus_dec`, and there alone. BSD, see `COPYING`.
- `src/opus_enc.h`, `.c`: three plain functions over it, with what `opus_encoder.c` does for a call's speech. 16 kHz, one
  channel, 40 ms a packet, SILK wideband, 24 kbit/s, 160 bytes at the most, the packet before again in each (FEC).
- `src/opus_enc_float.h`: read before each of the files: how Opus is set, and its doubles made floats.
- `src/s3`: Opus's own hooks for a processor's quick ways, for the S3's: the same bits in fewer instructions.
- `build.py`: how it is built. 40 KB of program. All its memory is the caller's, PSRAM will do: 10 KB, and 32 KB of stack.

## In floats

SILK measures a voice either in floating point (`silk/float`) or in whole numbers (`silk/fixed`). The app's copy has the
first only, so that is the one here, in single precision, which the S3 does in hardware. What goes into a packet's bits is
worked out in whole numbers either way. Built with doubles and set as the app's is, it makes the app's packets byte for
byte; in floats, a voice as near to what was said.

## How hard it tries

`OPUS_ENC_COMPLEXITY`, or `talk codec time <0-10>` on a Recon for what one really takes. Here reckoned, by running the
board's program instruction by instruction with the caches it has, on a core of its own at 240 MHz; and how much of the
words is left at the beeper (ESTOI, 0.8 to 4.5 kHz: the voice itself 0.92, as ADPCM 0.74):

| | ms a packet of 40 | the longest | words |
|---|---|---|---|
| 0 | 11 | 15 | 0.871 |
| 1 | 12 | 16 | 0.872 |
| 2 | 17 | 24 | 0.876 |
| 3 | 18 | 23 | 0.878 |
| 4, 5 | 22 | 27 | 0.886 |
| 6, 7 | 27 | 34 | 0.888 |
| 8 to 10 | 34 | 43 | 0.891 |

A newer Opus: copy the same files over, here and in `lib/opus_dec`, then run `test/host/run_tests.sh` (`opus_enc_test`
holds its packets against the app's, which have to be new ones too, and gives it noise, clicks, silence and lost packets).

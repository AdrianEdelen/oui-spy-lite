# Opus's decoder

Xiph's Opus 1.6.1 (opus-codec.org), its decoder alone: what the phone and Mac apps' voices over TALK
are read with, so that they play on the Recon's own beeper (`lib/recon_shell/src/piezo_voice.h`).

- `src/opus`: Xiph's files, not changed, the same bytes as the app's copy in
  `app/native/opus_codec/third_party/opus`; only those the decoder needs. BSD, see `COPYING`.
- `src/opus_dec.h`, `.c`: three plain functions over it.
- `build.py`: how it is built. Whole numbers only (the same sound as the app's to 93 dB), 91 KB of
  program. All its memory is the caller's: 42 KB, in PSRAM, only while a voice plays.

The encoder beside it (`lib/opus_enc`) takes the headers, the tables and the functions both need from here.

A newer Opus: copy the same files over, then run `test/host/run_tests.sh` (`piezo_voice_test` reads
packets of the app's with it, and 60,000 random ones).

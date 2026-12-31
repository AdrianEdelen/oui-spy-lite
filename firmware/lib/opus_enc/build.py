# How Opus's encoder is built here (README.md). The files both need, headers and tables, are the decoder's (lib/opus_dec)
# and stay there. -iquote as there: the headers are these two libraries' own business. opus_enc_float.h comes before
# every file. Small rather than quick (-Os): in the products that fill most of its time there is nothing left to gain,
# and what does not fit the code cache is fetched from flash, every frame again. Without the project's way round a fault
# of the first ESP32's PSRAM, which an S3 has not: it is a tenth of the time here.
import os
Import("env")
here = os.path.join(os.getcwd(), "src")
dec = os.path.join(os.getcwd(), "..", "opus_dec", "src", "opus")
own = [os.path.join(here, "s3"), os.path.join(here, "opus", "silk"), os.path.join(here, "opus", "silk", "float")]
env.Append(CCFLAGS=["-Os", "-w", "-mno-fix-esp32-psram-cache-issue", "-fsingle-precision-constant", "-include", os.path.join(here, "opus_enc_float.h")]
           + ["-iquote" + d for d in own + [os.path.join(dec, d) for d in ("include", "celt", "silk")]])

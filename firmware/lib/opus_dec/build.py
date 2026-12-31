# How Opus is built here (README.md): the decoder alone, in whole numbers, its scratch memory the caller's
# (opus_dec.c). Where its headers are is this library's own business: -iquote goes to its own files only, an -I would
# reach every file that includes opus_dec.h, and Opus has a main.h, a debug.h and a modes.h.
import os
Import("env")
top = os.path.join(os.getcwd(), "src", "opus")
env.Append(
    CCFLAGS=["-O2", "-w"] + ["-iquote" + os.path.join(top, d) for d in ("include", "src", "celt", "silk")],
    CPPDEFINES=["OPUS_BUILD", "FIXED_POINT", "DISABLE_FLOAT_API", "NONTHREADSAFE_PSEUDOSTACK", "HAVE_LRINT", "HAVE_LRINTF", ("OPUS_EXPORT", "")],
)

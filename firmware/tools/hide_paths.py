# Pre-build: the source paths an image holds (__FILE__, in ESP_ERROR_CHECK and assert) from the
# firmware's own folder (./lib/..., ./sky-spy-c5/src/...) and from the package store (pio/...),
# never the folder or the home it was built in: the same text wherever it is built, and no
# account or folder name in an image the app carries.
import os
Import("env")
top = os.path.abspath(os.path.join(env.subst("$PROJECT_DIR"), ".."))
pkgs = os.path.abspath(env.subst("$PROJECT_PACKAGES_DIR"))
env.Append(CCFLAGS=["-fmacro-prefix-map=%s=." % top, "-fmacro-prefix-map=%s=pio" % pkgs])

"""PlatformIO post-script that transparently enables ccache via masquerade symlinks."""

import os
import shlex
import shutil

Import("env", "projenv")  # type: ignore[name-defined]  # noqa: F821


def _compiler_basename(target_env, var_name):
    raw = str(target_env.subst(f"${var_name}")).strip()
    if not raw:
        return None
    parts = shlex.split(raw)
    if not parts:
        return None
    name = os.path.basename(parts[0])
    if not name or name == "ccache":
        return None
    return name


def _ensure_symlink(link_path, target_path):
    if os.path.islink(link_path):
        try:
            if os.readlink(link_path) == target_path:
                return
        except OSError:
            pass
        os.unlink(link_path)
    elif os.path.exists(link_path):
        return
    try:
        os.symlink(target_path, link_path)
    except FileExistsError:
        if os.path.islink(link_path) and os.readlink(link_path) != target_path:
            os.unlink(link_path)
            os.symlink(target_path, link_path)


def _setup_ccache():
    if os.environ.get("OUISPY_NO_CCACHE") == "1" or os.name != "posix":
        return

    ccache_path = shutil.which("ccache")
    if not ccache_path:
        return

    build_dir = env.subst("$BUILD_DIR")  # noqa: F821
    bin_dir = os.path.join(os.path.dirname(build_dir), ".ccache-bin")
    os.makedirs(bin_dir, exist_ok=True)

    compilers = set()
    for target_env in (env, projenv):  # noqa: F821
        for key in ("CC", "CXX"):
            name = _compiler_basename(target_env, key)
            if name:
                compilers.add(name)

    if not compilers:
        return

    for name in sorted(compilers):
        _ensure_symlink(os.path.join(bin_dir, name), ccache_path)

    repo_root = os.path.abspath(os.path.join(env.subst("$PROJECT_DIR"), "..", ".."))  # noqa: F821
    defaults = {
        "CCACHE_DIR": os.path.expanduser("~/.ccache"),
        "CCACHE_NOHASHDIR": "1",
        "CCACHE_COMPRESS": "1",
        "CCACHE_BASEDIR": repo_root,
    }

    for target_env in (env, projenv):  # noqa: F821
        target_env.PrependENVPath("PATH", bin_dir)
        env_map = target_env["ENV"]
        if "HOME" in os.environ:
            env_map["HOME"] = os.environ["HOME"]
        for k, v in os.environ.items():
            if k.startswith("CCACHE_"):
                env_map[k] = v
        for k, v in defaults.items():
            if k not in env_map:
                env_map[k] = v


_setup_ccache()

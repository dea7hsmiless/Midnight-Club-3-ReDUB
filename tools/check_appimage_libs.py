#!/usr/bin/env python3
"""Keep the AppImage's bundled libraries out of the driver's way.

The AppImage sets LD_LIBRARY_PATH to its own usr/lib, so a library it ships
always wins over the host's. That is right for things the build produces
(SDL, FFmpeg, dbus) and wrong for libraries that must agree with the host's
drivers and configuration:

  GL / EGL / Vulkan / GBM / DRM   chosen by the installed GPU driver
  alsa / pulse / pipewire / jack  talk to the running sound server and read
                                  its config, and load driver modules

Bundling the build container's copy of the sound stack pins every player to
that container's ABI. It stayed invisible until a host moved past it: 0.2.7
carried alsa-lib 1.2.11 and libpulse 16.1 (Ubuntu 24.04) in front of Ubuntu
26.04's newer PipeWire/SOF stack on AMD hardware, and the game went silent.

So the exclusion list in package.py must keep matching them. This test fails
if a change drops one, and also if it starts swallowing ordinary bundled
libraries.
"""
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PACKAGE = REPO / "tools" / "appimage" / "package.py"

# Libraries that must come from the host.
HOST_OWNED = [
    # the sound stack
    "libasound.so.2", "libpulse.so.0", "libpulsecommon-16.1.so",
    "libpulse-simple.so.0", "libpulse-mainloop-glib.so.0",
    "libasound_module_pcm_pulse.so.0", "libasound_module_pcm_jack.so.0",
    "libjack.so.0", "libpipewire-0.3.so.0", "libsndio.so.7",
    # the graphics driver's own libraries
    "libGL.so.1", "libEGL.so.1", "libGLX.so.0", "libGLdispatch.so.0",
    "libgbm.so.1", "libvulkan.so.1", "libdrm.so.2",
    # libc
    "libc.so.6", "libm.so.6", "ld-linux-x86-64.so.2",
]

# Libraries that must keep shipping inside the AppImage: they are what makes
# it portable, and no host is expected to have the right ones.
BUNDLED = [
    "libSDL2-2.0.so.0", "libSDL2_mixer-2.0.so.0", "libSDL2_ttf-2.0.so.0",
    "libavcodec.so.60", "libavformat.so.60", "libavutil.so.58",
    "libdbus-1.so.3", "libsamplerate.so.0", "libxkbcommon.so.0",
    "libdecor-0.so.0", "libwayland-client.so.0", "libX11.so.6",
    "libOpenAL.so.1",
    # names that merely start like a host library must not be caught
    "libpulsee.so.1", "libpulsebindings.so.1", "libpulseaudio.so.1",
    "libjackaudio.so.2", "libsndioextra.so.1", "libisl.so.23",
]


def find_exclude():
    """Pull the exclude pattern out of package.py as written."""
    text = PACKAGE.read_text(encoding="utf-8")
    match = re.search(r"^exclude\s*=\s*re\.compile\((r'.*')\)\s*$", text, re.M)
    if not match:
        return None
    # the pattern is a raw string literal in the source
    literal = match.group(1)
    assert literal.startswith("r'") and literal.endswith("'")
    return literal[2:-1]


def main():
    pattern = find_exclude()
    if pattern is None:
        print("  package.py: no exclude = re.compile(r'...') line found")
        return 1
    try:
        exclude = re.compile(pattern)
    except re.error as exc:
        print(f"  package.py: the exclude pattern does not compile: {exc}")
        return 1

    problems = []
    for name in HOST_OWNED:
        if not exclude.match(name):
            problems.append(f"{name} would be bundled; it must come from the host")
    for name in BUNDLED:
        if exclude.match(name):
            problems.append(f"{name} would be dropped; the AppImage needs it")

    if problems:
        for problem in problems:
            print(f"  {problem}")
        return 1
    print(f"  AppImage library policy: {len(HOST_OWNED)} host-owned, "
          f"{len(BUNDLED)} bundled as intended")
    return 0


if __name__ == "__main__":
    sys.exit(main())

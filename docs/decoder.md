# Linux H.264 decoding

Prefer your distribution’s matching **libavcodec and libavutil runtime and
development packages** with FFmpeg’s native `h264` decoder enabled. Build
Frostlight on that system using the [Linux install guide](install.md).
A command-line FFmpeg executable may use different libraries.

The installer runs the viewer’s `--test` check without a display, login or
connection. To repeat it after installation, run

```sh
"$HOME/.local/lib/frostlight/frostlight" --test
```

Success prints `Logical key mapping OK` after checking the keys and decoding
a synthetic BT.709 frame in software. The viewer needs a picture immediately
from the first packet so it can acknowledge that frame. On Fedora 44 we saw
OpenH264 buffer the first frame and lose color metadata. A build offering
only `libopenh264` cannot pass this check. Forcing software decoding with
`FROSTLIGHT_DECODER=software` bypasses VAAPI but still needs native `h264`.

## Private software decoder for a local source install

If matching packages are unavailable, build a minimal shared FFmpeg in a
dedicated, permanent directory owned by your user. The following recipe was
tested with FFmpeg 7.1.6 on ARM64. Use a maintained release from a trusted
source and verify the archive before unpacking. You need a C toolchain,
Make and, on x86, NASM. This build omits hardware acceleration and programs.

Start in a fresh FFmpeg source directory. Use an absolute prefix with no
spaces, commas or colons. Keep the prefix and its parents protected from
writes by other users. Do not use a shared or temporary directory.

```sh
prefix="$HOME/.local/opt/frostlight-ffmpeg"
mkdir -p -m 700 "$prefix"
./configure --prefix="$prefix" --disable-autodetect --disable-everything \
  --disable-programs --disable-doc --disable-network --disable-avfilter \
  --disable-avformat --disable-avdevice --disable-swscale --disable-swresample \
  --enable-decoder=h264 --enable-shared --disable-static
make -j2 && make install
```

Then, from the Frostlight **source** directory, use a clean build environment
with the normal [build prerequisites](install.md). The subshell selects the
headers and libraries at build time and embeds the directory for later desktop
launches. No system library replacement or global `LD_LIBRARY_PATH` is needed.

```sh
(
  prefix="$HOME/.local/opt/frostlight-ffmpeg"
  unset CARGO_ENCODED_RUSTFLAGS LD_LIBRARY_PATH
  export PKG_CONFIG_PATH="$prefix/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
  export RUSTFLAGS="-C link-arg=-Wl,-rpath,$prefix/lib"
  pkg-config --variable=prefix libavcodec
  pkg-config --variable=prefix libavutil
  ./install-linux
)
"$HOME/.local/lib/frostlight/frostlight" --test
```

Both prefixes printed by `pkg-config` should point to your private build.
`CARGO_ENCODED_RUSTFLAGS` takes precedence over `RUSTFLAGS`, so the example
clears it locally. The embedded path is specific to this machine. Do not
use this recipe for `--package` or prebuilt archives. Keep that directory
available, update FFmpeg for security fixes, and rebuild Frostlight if you
move the prefix or change library majors.

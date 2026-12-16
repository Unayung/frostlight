# Resident Mac query bridge

Run `frostlight --bridge resident` over a non-PTY SSH channel. The bridge writes
`FROSTLIGHT-RESIDENT 1\n` once and flushes it. A client must verify the greeting
and a complete ping reply before considering this connection ready.

Each request is one exact ASCII word followed by LF, at most 512 bytes including
LF. Each reply starts with an unsigned 32-bit big-endian byte count followed by
that many bytes, up to 32 MiB. Requests are answered in order. A zero-length
payload is valid, for example when there are no targets.

| Request | Reply |
| --- | --- |
| `ping` | `PONG\n` from the signed query host |
| `catalog` | Existing app and window catalog JSON |
| `targets` | Existing tab-separated window listing |
| `status` | Existing capture, input and Accessibility preflight flags |

An invalid complete line gets a framed `ERROR <reason>\n` and parsing resumes at
the next line. A missing LF at the limit or at EOF gets one error and closes
the channel. Clean EOF between requests exits silently. A metadata error such
as denied capture permission stays inside its reply. On a local transport error
or an executable change, the bridge sends an error if possible and exits.
Discard a short, malformed or oversized reply and reconnect with a new bridge.

## Lifetime and privacy

Each request opens a short connection to the executable-specific Unix socket.
Both sides check the peer UID. The existing private directory, launch lock and
single host owner apply. A connection lost during retirement gets one retry.
Setup can retire the host after a permission change. The next ping starts a
fresh host through LaunchServices. Replacing the app invalidates the old
bridge on its next request.

A ping resets the signed host's 15-minute idle deadline. Its Rust handler
returns before any TCC preflight, window enumeration, capture, pin resolution
or input. Explicit metadata requests use the existing native query paths.
Preview, input tests, app launches, session management and streaming commands
are unavailable on this channel. Closing the bridge leaves the shared host
to expire normally and has no effect on an active stream.

## Verification and launch timing

On macOS, `cargo test --locked host::service` uses synthetic data and local
sockets. It covers fragmented and invalid requests, empty and binary replies,
size limits, EOF, retirement and transport errors. Use a fresh directory
for an ad hoc test build to leave the installed host untouched.

```sh
stage=$(mktemp -d)
FROSTLIGHT_APP_DIR="$stage" FROSTLIGHT_SIGN=- ./build.sh
printf 'ping\nping\n' | "$stage/frostlight.app/Contents/MacOS/frostlight" --bridge resident | hexdump -C
```

The first ping can launch a background query host. Expect the greeting followed
by two copies of `00 00 00 05 50 4f 4e 47 0a`. Removing the staged bundle lets
its host detect the missing executable and exit.

On an M4 Pro, two local bridges alternating 100 pings shared one staged
host socket. Median warm round trip was 0.035 ms. Retiring that host allowed
the same bridge to restart it. Replacing the staged executable produced a
framed error, EOF and removal of the old socket.

A separate launch probe timed the interval from requesting a new instance to
accepting its connection on a private socket. The staged worker then rejected
an invalid access argument before permission checks. After two warm-ups per
path, 12 alternating samples per path gave medians of 59 ms with
`/usr/bin/open -gn` and 42 ms with a temporary signed parent using
`NSWorkspace` to start a new instance. This excludes SSH, capture startup and
first-frame delivery. The experiment did not validate TCC grants or end-to-end
savings. Production keeps one independent LaunchServices launch per stream.
The query host has no worker dispatch authority, so a lost query reply can
never duplicate a launch.

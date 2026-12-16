# Linux tray

With the [connection manager](manager.md) running in a graphical session,
a blue snowflake appears in panels that support StatusNotifierItem. The tray
uses Python 3 with PyGObject and Gio (`python-gobject` on Arch) and your
session D-Bus. On Waybar, the panel needs its tray module.

Click the snowflake to open Frostlight. Hover for details or right-click
to see each Mac and reconnect it. The dot is green for a verified connection,
amber while connecting, red for an offline Mac or unavailable manager, and
gray when idle. If several Macs are saved, an offline or connecting Mac takes
priority. The menu distinguishes the Macs by SSH destination.

A verified SSH connection can reach a locked Mac. Unlock it on the Mac.
The alpha excludes experimental Apple sign-in. Closing a viewer or
stopping the manager does not lock the desktop.

## If the icon is missing

Run `frostlight manager status --json`. This checks the manager without starting
it. Use the launcher with a saved Mac to start the service. Check that the
user service has a graphical session and that
`python3 -c 'from gi.repository import Gio, GLib'` succeeds. The tray registers
again when the panel restarts. It does not edit panel settings or add an
autostart entry. Without tray support, use the launcher and manager commands.

The installer places `frostlight-manager.service` in
`$XDG_DATA_HOME/systemd/user` (normally `~/.local/share/systemd/user`).
It reloads available user unit definitions without enabling or restarting the
service. The manager starts one tray helper, which exits with it. To exercise
the tray in isolation, run `./tests/tray` on Linux with `dbus-run-session`,
PyGObject and desktop-file-utils. The test uses a temporary home, a private
bus and fake commands.

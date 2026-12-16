# Frostlight

The primary task is opening a Mac app from a Linux desktop. A saved shortcut
should get the user back to the right Mac and app without another search.
If several windows match, let the user choose. Desktop streaming covers the
menu bar, system dialogs and workflows that cross app boundaries.

Frostlight targets a signed macOS host and a native Wayland client. Both ends
share one Mac login. Keep the destination, connection state and control
permissions visible. Window previews stay in memory. Closing the launcher
must leave independent viewers running.

See the [first app walkthrough](README.md) and [launcher design](DESIGN.md).

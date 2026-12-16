# Upgrading from wormlight or Beam

Use the same revision on both endpoints. Close old mirrors before starting a
new stream. Both ends must support FROST2. See [installation](install.md)
for prerequisites and removal instructions.

## Mac

Run `./build.sh` from the project root. Keep the same Apple Development
identity if you used one before. You can select it with `FROSTLIGHT_SIGN`.
The bundle ID stays `com.bgub.beam`. Hidden `wormlight.app` and `Beam.app`
links preserve older launch paths and desktop agents. If a rebuild changes
privacy grants, reopen the app, recheck permissions and close setup.

## Linux

Run `./install-linux` as the same user. Existing Frostlight directories take
precedence. On first install, the installer can copy settings, machines and
icons from wormlight, then Beam, leaving the originals for rollback. Owned
pins keep their desktop IDs and machine selectors. Older unqualified pins
follow the default Mac. The installer keeps compatible command aliases
where paths are free or contain recognized wrappers.

Existing SSH keys and aliases still work. Run `frostlight doctor studio`
with your own SSH destination, then try an existing pin. Review the
[compatibility notes](compatibility.md) before changing an installation
that uses experimental native Apple sign-in.

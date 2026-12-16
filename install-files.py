"""Commit validated programs, menu entries and their uninstall receipt."""
import hashlib
import json
import os
import pwd
import shutil
import subprocess
import sys
from contextlib import ExitStack
from pathlib import Path
from tempfile import TemporaryDirectory


def xdg(name, fallback):
    path = Path(os.getenv(name, ""))
    return path if path.is_absolute() else home / fallback


home = Path.home()
data = xdg("XDG_DATA_HOME", ".local/share")
config = xdg("XDG_CONFIG_HOME", ".config")
if not home.is_absolute() or any(c in str(p) for p in (home, data, config) for c in "\r\n"):
    sys.exit("Use absolute HOME and single-line XDG paths.")
bin_dir = home / ".local/bin"
lib = home / ".local/lib/frostlight"
receipt = lib / ".install.json"
apps = data / "applications"
menu = apps / "frostlight.desktop"
palette = apps / "frostlight-launcher.desktop"
unit = data / "systemd/user/frostlight-manager.service"
cli = bin_dir / "frostlight"
shortcut = bin_dir / "frostlight-launcher"
helper = lib / "frostlight-session"
commands = ("frostlight", "frostlight-launcher", "frostlight-tray", "frostlight-drop", "doctor")
# Only the exact historical templates may be replaced without a receipt.
previous = {
    "wormlight": ("wormlight", "3f21b8c0b5d6ed1463bbae4eab3c912f0cbfd1c072ed7fce9bdc7b0bad3849db"),
    "beam": ("Beam", "b78f1792f2dafc8fbc1540f8a6f7b0f314510a360a1478ebce226c8092b52c3f"),
}
legacy_cli = "4fd45ad05698e3904a975c8215d4052601104e71c119a18770eacb9fc1557619"
legacy_drop = "426da5bac54a5a73f6443c3ff75e20b5f28b642497c1af71c4419093ea9392e2"
old_launcher = bin_dir / "wormlight-launcher"
managed = {cli, shortcut, helper, menu, palette, unit, old_launcher}
managed.update(lib / name for name in commands)
managed.update(bin_dir / name for name in previous)


def regular(path):
    return not path.is_symlink() and path.is_file()


def key(path):
    # Never follow the final link, including broken compatibility aliases.
    return str(path.parent.resolve() / path.name)


def fingerprint(path):
    if path.is_symlink():
        return "link:" + os.readlink(path)
    if path.is_file():
        return "sha256:" + hashlib.sha256(path.read_bytes()).hexdigest()
    return None


def read_receipt():
    if lib.is_symlink() or (lib.exists() and not lib.is_dir()):
        sys.exit(f"Refusing to use {lib}")
    if not os.path.lexists(receipt):
        return {}
    if regular(receipt):
        try:
            owned = json.loads(receipt.read_bytes())
            if (isinstance(owned, dict) and key(unit) in owned and key(cli) in owned
                    and all(isinstance(v, str) for v in owned.values())):
                return owned
        except ValueError:
            pass
    sys.exit(f"Invalid receipt or changed HOME or XDG_DATA_HOME: {receipt}")


def uninstall(owned):
    if not owned:
        sys.exit("No install receipt. No files removed. Upgrade first to register an older install.")
    # The receipt proves ownership only within a fixed set of local paths.
    for path in sorted(managed):
        if key(path) in owned and os.path.lexists(path):
            if fingerprint(path) == owned[key(path)]:
                path.unlink()
            else:
                print(f"Keeping changed file: {path}")
    receipt.unlink()
    if not any(lib.iterdir()):
        lib.rmdir()
    print("Removed installed files. Kept settings, pins, SSH configuration and session state.")


def desktop_exec(path):
    # The desktop reader unescapes the string, then parses the quoted argument.
    escapes = {"\\": "\\" * 4, "%": "%%", **{c: "\\\\" + c for c in '"$`'}}
    return '"' + str(path).translate(str.maketrans(escapes)) + '"'


def desktop(path, text):
    if shutil.which("desktop-file-validate"):
        with TemporaryDirectory() as folder:
            candidate = Path(folder) / path.name
            candidate.write_text(text, encoding="utf-8")
            subprocess.run(["desktop-file-validate", candidate], check=True)
    return text


def legacy_artifact(path, content):
    if path == cli:
        return True
    if path == lib / "frostlight-drop":
        return fingerprint(path) in ("sha256:" + legacy_drop, fingerprint(content))
    if path == lib / "frostlight-tray":
        return b'NAME = "org.frostlight.Tray"' in path.read_bytes()
    if path in (lib / "frostlight", lib / "frostlight-launcher", helper):
        binary = path.read_bytes()
        return binary.startswith(b"\x7fELF") and b".local/lib/frostlight" in binary
    return False


def copy_legacy(root, names):
    new = root / "frostlight"
    if os.path.lexists(new):
        return
    for brand in previous:
        old = root / brand
        if old.is_symlink() or not any((old / name).exists() for name in names):
            continue
        with TemporaryDirectory(dir=root) as folder:
            pending = Path(folder) / "frostlight"
            pending.mkdir(mode=0o700)
            for name in names:
                source = old / name
                if regular(source):
                    shutil.copy2(source, pending)
                elif name == "icons" and source.is_dir() and not source.is_symlink():
                    shutil.copytree(source, pending / name, symlinks=True)
            pending.rename(new)
        return


def pin_line(line):
    for brand, (title, _) in previous.items():
        old = bin_dir / brand
        for cmd in (desktop_exec(old), str(old), brand):
            prefix = f"Exec={cmd} remote "
            if line.startswith(prefix):
                return f"Exec={desktop_exec(cli)} remote " + line[len(prefix):]
        if line.startswith("Comment="):
            line = line.replace(f"with {title}", "with frostlight")
        if line.startswith(f"Icon={data}/{brand}/icons/"):
            source = Path(line[5:].rstrip())
            icon = data / "frostlight/icons" / source.name
            if regular(icon) and regular(source) and icon.read_bytes() == source.read_bytes():
                return f"Icon={icon}\n"
    return line


def legacy_pins():
    for pattern in ("beam-remote-*.desktop", "beam-mac-*.desktop"):
        for pin in apps.glob(pattern):
            if not regular(pin) or b"X-Beam-Remote=true" not in pin.read_bytes().splitlines():
                continue
            text = pin.read_text(encoding="utf-8")
            updated = "".join(map(pin_line, text.splitlines(keepends=True)))
            if updated != text:
                yield pin, desktop(pin, updated)


def aliases(owned, legacy, text):
    links = {shortcut: "../lib/frostlight/frostlight-launcher"}
    obsolete = []
    for brand, (title, digest) in previous.items():
        path = bin_dir / brand
        exact = fingerprint(path)
        if (not os.path.lexists(path) or exact == "sha256:" + digest
                or (exact == "link:frostlight" and (legacy or key(path) in owned))
                or (brand == "beam" and exact == "link:wormlight" and bin_dir / "wormlight" in links)):
            links[path] = "frostlight"
        old_menu = apps / f"{brand}.desktop"
        expected = text.replace("Name=frostlight\n", f"Name={title}\n").replace(
            desktop_exec(cli), desktop_exec(path))
        if regular(old_menu) and old_menu.read_bytes() == expected.encode():
            obsolete.append(old_menu)
    if fingerprint(old_launcher) == "link:../lib/wormlight/wormlight-launcher" or (
        fingerprint(old_launcher) == "link:frostlight-launcher" and (legacy or key(old_launcher) in owned)
    ):
        links[old_launcher] = "frostlight-launcher"
    for folder in {apps, Path(os.getenv("FROSTLIGHT_DEV_DIR") or apps)}:
        path = folder / "beam-apps.desktop"
        if regular(path):
            lines = path.read_bytes().splitlines()
            if b"Name=Beam Apps" in lines and any(f"Exec={cmd} launcher".encode() in lines
                    for cmd in ("beam", bin_dir / "beam", desktop_exec(bin_dir / "beam"))):
                obsolete.append(path)
    return links, obsolete


def commit(files, links, obsolete, retained):
    # Stage on each destination filesystem. Keep pins out of the uninstall
    # receipt but include their edits in the same rollback as the commands.
    with ExitStack() as staging, ExitStack() as rollback:
        pending = {}
        hashes = {key(p): fingerprint(p) for p in retained}
        for path, content in [*files.items(), *links.items(), *legacy_pins(), (receipt, None)]:
            path.parent.mkdir(parents=True, exist_ok=True)
            folder = staging.enter_context(TemporaryDirectory(dir=path.parent))
            tmp = pending[path] = Path(folder) / path.name
            if path == receipt:
                tmp.write_text(json.dumps(hashes, sort_keys=True) + "\n")
                tmp.chmod(0o600)
                continue
            if path in links:
                tmp.symlink_to(content)
            else:
                if isinstance(content, Path):
                    shutil.copyfile(content, tmp)
                else:
                    tmp.write_text(content, encoding="utf-8")
                mode = 0o755 if path == cli or path.parent == lib else 0o644
                tmp.chmod(mode if path in files else path.stat().st_mode & 0o777)
            if path in managed:
                hashes[key(path)] = fingerprint(tmp)
        for path in obsolete:
            backup = Path(staging.enter_context(TemporaryDirectory(dir=path.parent))) / path.name
            path.replace(backup)
            rollback.callback(backup.replace, path)
        for path, tmp in pending.items():
            if os.path.lexists(path):
                backup = tmp.with_name("previous")
                os.link(path, backup, follow_symlinks=False)
                rollback.callback(backup.replace, path)
            else:
                rollback.callback(path.unlink, missing_ok=True)
            tmp.replace(path)
        rollback.pop_all()


def install(owned, viewer, launcher, session=None):
    wrapper = Path("frostlight-launch").read_text(encoding="utf-8")
    tray = Path("frostlight-tray").read_text(encoding="utf-8")
    text = Path(menu.name).read_text(encoding="utf-8").replace("Exec=frostlight ", f"Exec={desktop_exec(cli)} ")
    hidden = text.split("Actions=", 1)[0] + "NoDisplay=true\nX-Frostlight-Palette=true\n"
    files = {
        lib / "frostlight": viewer, lib / "frostlight-launcher": launcher,
        lib / "doctor": Path("packaging/doctor"), lib / "frostlight-drop": Path("frostlight-drop"),
        lib / "frostlight-tray": tray, cli: wrapper,
        menu: desktop(menu, text), palette: desktop(palette, hidden), unit: Path(unit.name).read_text(),
    }
    if session:
        files[helper] = session
        files[cli] = wrapper.replace("apple_session=0", "apple_session=1")
        files[lib / "frostlight-tray"] = tray.replace("APPLE_SESSION = False", "APPLE_SESSION = True")
    elif os.path.lexists(helper) or (config / "frostlight/apple-session-mac-mini").exists():
        print("Core ignores previous Apple opt-ins. Use your full build to stop any active session.", file=sys.stderr)

    legacy = not owned and fingerprint(cli) == "sha256:" + legacy_cli
    for path, content in files.items():
        if isinstance(content, Path) and not regular(content):
            sys.exit(f"Missing or invalid artifact: {content}")
        if not os.path.lexists(path):
            continue
        if regular(path) and (
            owned.get(key(path)) == fingerprint(path)
            or (legacy and legacy_artifact(path, content))
            or (not owned and path.parent != lib and path.read_bytes() == content.encode())
        ):
            continue
        sys.exit(f"Refusing to replace {path}. Back up local changes first.")
    if not owned and lib.exists() and not cli.exists() and any(lib.iterdir()):
        sys.exit(f"Refusing to replace {lib}")
    links, obsolete = aliases(owned, legacy, text)
    if os.path.lexists(shortcut) and fingerprint(shortcut) != "link:" + links[shortcut]:
        sys.exit(f"Refusing to replace {shortcut}")
    retained = []
    if not session and regular(helper) and (
        owned.get(key(helper)) == fingerprint(helper) or (legacy and legacy_artifact(helper, None))
    ):
        retained.append(helper)
    copy_legacy(config, ("machines.json", "settings.json"))
    copy_legacy(data, ("icons",))
    commit(files, links, obsolete, retained)


if __name__ == "__main__":
    owned = read_receipt()
    if sys.argv[1:] == ["--uninstall"]:
        uninstall(owned)
    else:
        install(owned, *map(Path, sys.argv[1:]))
    # Never enable/start a service. A missing systemd session is normal.
    runtime = Path(os.getenv("XDG_RUNTIME_DIR", ""))
    if (runtime.is_absolute() and (runtime / "systemd/private").is_socket()
            and home == Path(pwd.getpwuid(os.getuid()).pw_dir) and shutil.which("systemctl")):
        try:
            subprocess.run(["systemctl", "--user", "daemon-reload"], check=True, timeout=15)
        except (OSError, subprocess.SubprocessError):
            print("Could not reload user units. Run systemctl --user daemon-reload.", file=sys.stderr)

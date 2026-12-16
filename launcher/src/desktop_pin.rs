// A main display has a Wayland identity, but no catalog bundle or app icon.
use crate::settings::{Machine, Machines, desktop_exec, home};
use anyhow::{Context, Result, ensure};
use std::{
    fs,
    io::Write,
    path::{Path, PathBuf},
};

fn entry(base: &Path, m: &Machine) -> PathBuf {
    base.join("applications")
        .join(format!("frostlight-desktop-{}.desktop", m.id))
}

pub fn pinned(base: &Path, m: &Machine) -> bool {
    let path = entry(base, m);
    let marker = format!("X-Frostlight-Desktop={}", m.id);
    path.symlink_metadata().is_ok_and(|meta| meta.is_file())
        && fs::read_to_string(path).is_ok_and(|s| s.lines().any(|line| line == marker))
}

fn contents(m: &Machine, multiple: bool) -> Result<String> {
    let label = if multiple { &m.host } else { "Mac" };
    let exe = desktop_exec(&home().join(".local/bin/frostlight"))?;
    // Leave windowed mode and privacy unset so the viewer reads today's defaults.
    Ok(format!(
        "[Desktop Entry]\nType=Application\nName=Desktop ({label})\nComment=Mirror the main display of {} with frostlight\nExec={exe} desktop --machine {}\nIcon=computer\nStartupWMClass=frostlight-desktop-{}\nCategories=Network;RemoteAccess;\nKeywords=Mac;Desktop;Screen;Share;Remote;Frostlight;\nX-Frostlight-Desktop={}\n",
        m.host,
        m.selector(),
        m.id,
        m.id
    ))
}

pub fn set(base: &Path, m: &Machine, multiple: bool, enabled: bool) -> Result<bool> {
    let path = entry(base, m);
    if !enabled {
        ensure!(pinned(base, m), "Not a frostlight desktop shortcut");
        fs::remove_file(path)?;
        return Ok(false);
    }
    let text = contents(m, multiple)?;
    if pinned(base, m) {
        if fs::read_to_string(&path)? != text {
            crate::settings::atomic_write(path, text.as_bytes())?;
        }
    } else {
        // Refuse collisions, including dangling symlinks and concurrent creates.
        let dir = path.parent().unwrap();
        fs::create_dir_all(dir)?;
        let mut tmp = tempfile::NamedTempFile::new_in(dir)?;
        tmp.write_all(text.as_bytes())?;
        tmp.persist_noclobber(path)
            .context("Cannot create desktop shortcut")?;
    }
    Ok(true)
}

// Adding a second Mac or returning to one changes the visible pin names.
pub fn sync(base: &Path, saved: &Machines, removed: Option<&Machine>) -> Result<()> {
    if let Some(m) = removed
        && pinned(base, m)
    {
        set(base, m, false, false)?;
    }
    for m in &saved.machines {
        if pinned(base, m) {
            set(base, m, saved.machines.len() > 1, true)?;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{os::unix::fs::symlink, process::Command};

    fn machine(id: &str, host: &str) -> Machine {
        Machine {
            id: id.into(),
            host: host.into(),
            ..Default::default()
        }
    }

    #[test]
    fn main_pin_follows_machine_and_current_defaults() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let base = dir.path();
        let mut m = machine("0123456789abcdef", "studio");
        m.settings.privacy = true;
        m.settings.windowed = true;
        let file = entry(base, &m);
        assert!(!pinned(base, &m));
        assert!(set(base, &m, false, true)?);
        assert!(pinned(base, &m));
        assert!(set(base, &m, false, true)?);
        assert!(
            Command::new("desktop-file-validate")
                .arg(&file)
                .status()?
                .success()
        );
        let text = fs::read_to_string(&file)?;
        assert!(text.contains("\nName=Desktop (Mac)\n"));
        assert!(text.contains("\nStartupWMClass=frostlight-desktop-0123456789abcdef\n"));
        let exe = desktop_exec(&home().join(".local/bin/frostlight"))?;
        assert!(text.contains(&format!(
            "\nExec={exe} desktop --machine id:0123456789abcdef\n"
        )));
        let other = machine("1123456789abcdef", "book");
        let mut saved = Machines {
            default: other.id.clone(),
            machines: vec![m.clone(), other.clone()],
        };
        sync(base, &saved, None)?;
        assert!(fs::read_to_string(&file)?.contains("Name=Desktop (studio)"));
        assert!(!entry(base, &other).exists());
        set(base, &other, true, true)?;
        saved.machines[0].host = "renamed".into();
        sync(base, &saved, None)?;
        assert!(fs::read_to_string(&file)?.contains("Name=Desktop (renamed)"));
        saved.machines.remove(0);
        sync(base, &saved, Some(&m))?;
        assert!(!file.exists());
        assert!(fs::read_to_string(entry(base, &other))?.contains("Name=Desktop (Mac)"));
        assert!(!set(base, &other, false, false)?);
        assert!(!entry(base, &other).exists());
        Ok(())
    }

    #[test]
    fn refuses_unowned_files_and_links() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let base = dir.path();
        let m = machine("0123456789abcdef", "studio");
        let file = entry(base, &m);
        fs::create_dir_all(file.parent().unwrap())?;
        let external = base.join("other");
        fs::write(&external, contents(&m, false)?)?;
        let unrelated = "X-Frostlight-Desktop=1123456789abcdef\n";
        fs::write(&file, unrelated)?;
        for link in [false, true] {
            if link {
                fs::remove_file(&file)?;
                symlink(&external, &file)?;
            }
            assert!(!pinned(base, &m));
            assert!(set(base, &m, true, true).is_err());
            assert!(set(base, &m, false, false).is_err());
            sync(base, &Machines::default(), Some(&m))?;
            assert_eq!(file.is_symlink(), link);
            assert_eq!(
                fs::read_to_string(&file)?,
                if link {
                    contents(&m, false)?
                } else {
                    unrelated.into()
                }
            );
        }
        fs::remove_file(external)?;
        assert!(set(base, &m, false, true).is_err());
        assert!(file.is_symlink());
        Ok(())
    }
}

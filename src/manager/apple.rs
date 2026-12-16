//! The independent Apple service owns authentication and session lifetime.
//! Only explicit, concurrent viewer requests share one in-flight helper.
use super::{Process, now, reply};
use crate::settings;
use anyhow::{Result, ensure};
use std::{
    env,
    io::Read,
    os::{fd::OwnedFd, unix::net::UnixStream},
    process::{Command, Stdio},
    thread,
    time::Duration,
};

fn enabled() -> bool {
    cfg!(apple_session)
        && settings::config()
            .with_file_name("apple-session-mac-mini")
            .is_file()
}

// This is informational. Never use it to authorize or skip an ensure.
pub fn status() -> &'static str {
    if !cfg!(apple_session) {
        return "unsupported";
    }
    let Ok(mut ctl) = Process::spawn(
        Command::new("systemctl")
            .args([
                "--user",
                "is-active",
                "--quiet",
                "frostlight-apple-mini.service",
            ])
            .stdin(Stdio::null())
            .stdout(Stdio::null()),
    ) else {
        return "unknown";
    };
    let deadline = now() + Duration::from_millis(750);
    while now() < deadline {
        match ctl.0.try_wait() {
            Ok(Some(exit)) => {
                return match exit.code() {
                    Some(0) => "active",
                    Some(3 | 4) if enabled() => "inactive",
                    Some(3 | 4) => "disabled",
                    _ => "unknown",
                };
            }
            Err(_) => break,
            Ok(None) => thread::sleep(Duration::from_millis(10)),
        }
    }
    "unknown"
}

pub struct Ensure {
    child: Process,
    mirror: bool,
    output: UnixStream,
    deadline: Duration,
    clients: Vec<(UnixStream, bool)>,
}

impl Ensure {
    fn start(mirror: bool) -> Result<Self> {
        let (output, stdout) = UnixStream::pair()?;
        output.set_nonblocking(true)?;
        let mut helper = Command::new(env::current_exe()?.with_file_name("frostlight-session"));
        helper
            .arg("ensure")
            .stdin(Stdio::null())
            .stdout(Stdio::from(OwnedFd::from(stdout)));
        if mirror {
            helper.arg("--mirror");
        }
        Ok(Self {
            child: Process::spawn(&mut helper)?,
            output,
            mirror,
            deadline: now() + Duration::from_secs(330),
            clients: vec![],
        })
    }

    pub fn join(slot: &mut Option<Self>, socket: UnixStream, mirror: bool) -> Result<()> {
        ensure!(enabled(), "Apple sessions disabled");
        if slot.is_none() {
            *slot = Some(Self::start(mirror)?);
        }
        let pending = slot.as_mut().unwrap();
        ensure!(pending.clients.len() < 32, "Too many sign-in requests");
        pending.clients.push((socket, mirror));
        Ok(())
    }

    fn result(&mut self) -> Result<Option<Vec<u8>>> {
        if let Some(exit) = self.child.0.try_wait()? {
            ensure!(exit.success() && enabled(), "Sign-in stopped");
            let mut data = vec![];
            // A descendant retaining stdout cannot stall the manager.
            (&self.output).take(15).read_to_end(&mut data)?;
            ensure!(
                data.is_empty() || (self.mirror && data == b"CHECK_CONSOLE\n"),
                "Invalid session reply"
            );
            return Ok(Some(data));
        }
        ensure!(now() < self.deadline, "Sign-in timeout");
        Ok(None)
    }

    pub fn poll(slot: &mut Option<Self>) -> bool {
        let Some(pending) = slot else {
            return false;
        };
        let data = match pending.result() {
            Ok(None) => return false,
            Ok(Some(data)) => Some(data),
            Err(_) => None,
        };
        for (socket, mirror) in slot.take().unwrap().clients {
            match data.as_deref() {
                // A mirror can defer the check to the stream. A window cannot.
                Some(b"CHECK_CONSOLE\n") if !mirror => {
                    let _ = Self::join(slot, socket, false);
                }
                Some(bytes) => reply(socket, b'+', bytes),
                None => reply(socket, b'!', b"Apple session did not start"),
            }
        }
        true
    }
}

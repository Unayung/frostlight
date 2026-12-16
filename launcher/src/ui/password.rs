use super::*;
use anyhow::{Result, ensure};
use std::{
    io::{self, Write},
    os::{fd::AsFd, unix::net::UnixStream},
};
use zeroize::{Zeroize, Zeroizing};

const LOCK: &str = "M6 10h12a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2v-8a2 2 0 0 1 2-2ZM7 10V7a5 5 0 0 1 10 0v3M12 15v2";
const LIMIT: usize = 256;

struct Entry {
    bytes: Zeroizing<[u8; LIMIT]>,
    len: usize,
}

impl Default for Entry {
    fn default() -> Self {
        Self {
            bytes: Zeroizing::new([0; LIMIT]),
            len: 0,
        }
    }
}

impl Entry {
    fn push(&mut self, ch: &str) -> bool {
        if ch.len() != 1 || !(32..=126).contains(&ch.as_bytes()[0]) || self.len == LIMIT {
            return false;
        }
        self.bytes[self.len] = ch.as_bytes()[0];
        self.len += 1;
        true
    }
    fn backspace(&mut self) {
        if self.len > 0 {
            self.len -= 1;
            self.bytes[self.len].zeroize();
        }
    }
    fn clear(&mut self) {
        self.bytes.zeroize();
        self.len = 0;
    }
    fn submit(&mut self, out: &mut impl Write) -> io::Result<()> {
        let result = out
            .write_all(&(self.len as u16).to_be_bytes())
            .and_then(|_| out.write_all(&self.bytes[..self.len]));
        self.clear();
        result
    }
}

struct Prompt {
    focus: FocusHandle,
    user: String,
    theme: Theme,
    entry: Entry,
    warning: bool,
    socket: UnixStream,
}

impl Prompt {
    fn finish(&mut self, cx: &mut Context<Self>) {
        if self.entry.len > 0 && !self.warning {
            let _ = self.entry.submit(&mut self.socket);
            cx.quit();
        }
    }
    fn key(&mut self, e: &KeyDownEvent, _: &mut Window, cx: &mut Context<Self>) {
        let k = &e.keystroke;
        if k.modifiers.alt || k.modifiers.platform {
            return;
        }
        if k.modifiers.control {
            if k.key != "u" {
                return;
            }
            self.entry.clear();
            self.warning = false;
        } else {
            match k.key.as_str() {
                "escape" => return cx.quit(),
                "enter" | "kp_enter" => return self.finish(cx),
                "backspace" => {
                    if !self.warning {
                        self.entry.backspace();
                    }
                    self.warning = false;
                }
                _ => {
                    let Some(ch) = &k.key_char else { return };
                    self.warning = self.warning || !self.entry.push(ch);
                }
            }
        }
        cx.notify();
    }
}

impl Render for Prompt {
    fn render(&mut self, _: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        let t = self.theme;
        let empty = self.entry.len == 0;
        let enabled = !empty && !self.warning;
        let field = line()
            .h(px(44.))
            .w_full()
            .px(px(14.))
            .bg(rgb(t.well))
            .border_1()
            .border_color(rgb(t.accent))
            .rounded(px(8.))
            .child(text(
                if empty {
                    "Mac password".into()
                } else {
                    "•".repeat(self.entry.len.min(32))
                },
                if empty { t.sub } else { t.fg },
                16.,
            ))
            .when(!empty, |d| {
                d.child(div().ml(px(2.)).w(px(1.)).h(px(18.)).bg(rgb(t.accent)))
            });
        let actions = line()
            .w_full()
            .justify_end()
            .gap(px(10.))
            .child(
                line()
                    .id("cancel")
                    .h(px(36.))
                    .px(px(16.))
                    .rounded(px(7.))
                    .cursor_pointer()
                    .hover(|s| s.bg(rgb(t.selected)))
                    .child(text("Cancel", t.fg, 14.))
                    .on_click(|_, _, cx| cx.quit()),
            )
            .child(
                line()
                    .id("unlock")
                    .h(px(36.))
                    .px(px(18.))
                    .rounded(px(7.))
                    .bg(rgb(if enabled { t.accent } else { t.selected }))
                    .when(enabled, |d| d.cursor_pointer().hover(|s| s.opacity(0.85)))
                    .child(
                        text("Unlock Mac", if enabled { t.well } else { t.sub }, 14.)
                            .font_weight(FontWeight::SEMIBOLD),
                    )
                    .on_click(cx.listener(|s, _, _, cx| s.finish(cx))),
            );
        col()
            .size_full()
            .bg(rgb(t.well))
            .items_center()
            .justify_center()
            .font_family("Adwaita Sans")
            .track_focus(&self.focus)
            .on_key_down(cx.listener(Self::key))
            .child(
                col()
                    .w(px(432.))
                    .bg(rgb(t.bg))
                    .rounded(px(14.))
                    .p(px(24.))
                    .gap(px(18.))
                    .child(
                        line()
                            .gap(px(14.))
                            .child(
                                line()
                                    .size(px(44.))
                                    .justify_center()
                                    .rounded(px(12.))
                                    .bg(rgb(t.selected))
                                    .child(symbol(LOCK, t.accent, 23.)),
                            )
                            .child(
                                col()
                                    .gap(px(2.))
                                    .child(
                                        text("Unlock mac-mini", t.fg, 20.)
                                            .font_weight(FontWeight::SEMIBOLD),
                                    )
                                    .child(text(
                                        format!("Frostlight  ·  {}", self.user),
                                        t.sub,
                                        14.,
                                    )),
                            ),
                    )
                    .child(col().gap(px(9.)).child(field).child(text(
                        if self.warning {
                            "Use up to 256 US keyboard characters. Ctrl+U clears."
                        } else {
                            "Signs in and keeps the Mac unlocked for up to 7 days."
                        },
                        if self.warning { t.accent } else { t.sub },
                        13.,
                    )))
                    .child(actions),
            )
    }
}

pub(crate) fn open() -> Result<()> {
    let user = std::env::args().nth(2).unwrap_or_default();
    ensure!(
        settings::valid(&user) && user.len() <= 64,
        "Invalid console user"
    );
    let socket = UnixStream::from(io::stdin().as_fd().try_clone_to_owned()?);
    ensure!(
        socket.peer_addr()?.is_unnamed(),
        "Expected a private session socket"
    );
    Application::new().run(move |cx| {
        let size = size(px(432.), px(248.));
        let bounds = Bounds::centered(None, size, cx);
        cx.on_window_closed(|cx| cx.quit()).detach();
        cx.open_window(
            WindowOptions {
                window_bounds: Some(WindowBounds::Windowed(bounds)),
                window_min_size: Some(size),
                kind: WindowKind::Floating,
                app_id: Some("frostlight-password".into()),
                titlebar: None,
                is_resizable: false,
                ..Default::default()
            },
            move |window, cx| {
                cx.new(|cx| {
                    let focus = cx.focus_handle();
                    window.focus(&focus);
                    Prompt {
                        focus,
                        user,
                        theme: Theme::load(),
                        entry: Entry::default(),
                        warning: false,
                        socket,
                    }
                })
            },
        )
        .expect("Cannot open Frostlight sign-in");
        cx.activate(true);
    });
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{Entry, LIMIT};
    #[test]
    fn entry_is_bounded_and_erased() {
        let mut e = Entry::default();
        assert!(!e.push("é") && !e.push("\n"));
        for _ in 0..LIMIT {
            assert!(e.push("A"));
        }
        assert!(!e.push("a"));
        e.clear();
        for c in ["a", "%", " ", "1"] {
            assert!(e.push(c));
        }
        e.backspace();
        assert!(e.push("!"));
        let mut out = vec![];
        e.submit(&mut out).unwrap();
        assert_eq!(out, b"\0\x04a% !");
        assert!(e.bytes.iter().all(|&b| b == 0));
    }
}

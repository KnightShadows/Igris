mod app;
mod engine;
mod ui;

use std::io;
use std::process::{Command, Stdio};
use std::time::Duration;

use app::{App, Mode, TabContent};
use crossterm::event::{
    self, DisableMouseCapture, EnableMouseCapture, Event, KeyCode, KeyEventKind, KeyModifiers,
    MouseEventKind,
};
use crossterm::execute;
use crossterm::terminal::{
    disable_raw_mode, enable_raw_mode, EnterAlternateScreen, LeaveAlternateScreen,
};
use engine::EngineClient;
use ratatui::backend::CrosstermBackend;
use ratatui::Terminal;

fn setup_terminal() -> io::Result<Terminal<CrosstermBackend<io::Stdout>>> {
    enable_raw_mode()?;
    let mut stdout = io::stdout();
    execute!(stdout, EnterAlternateScreen, EnableMouseCapture)?;
    Terminal::new(CrosstermBackend::new(stdout))
}

fn restore_terminal(terminal: &mut Terminal<CrosstermBackend<io::Stdout>>) {
    let _ = disable_raw_mode();
    let _ = execute!(
        terminal.backend_mut(),
        LeaveAlternateScreen,
        DisableMouseCapture
    );
    let _ = terminal.show_cursor();
}

fn copy_to_clipboard(text: &str) -> bool {
    #[cfg(windows)]
    {
        let escaped = text.replace('\'', "''");
        Command::new("powershell")
            .args([
                "-NoProfile",
                "-Command",
                &format!("Set-Clipboard -Value '{}'", escaped),
            ])
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .status()
            .map(|s| s.success())
            .unwrap_or(false)
    }
    #[cfg(target_os = "macos")]
    {
        use std::io::Write;
        Command::new("pbcopy")
            .stdin(Stdio::piped())
            .spawn()
            .and_then(|mut c| {
                if let Some(mut stdin) = c.stdin.take() {
                    stdin.write_all(text.as_bytes())?;
                }
                c.wait()
            })
            .map(|s| s.success())
            .unwrap_or(false)
    }
    #[cfg(all(unix, not(target_os = "macos")))]
    {
        use std::io::Write;
        Command::new("xclip")
            .args(["-selection", "clipboard"])
            .stdin(Stdio::piped())
            .spawn()
            .and_then(|mut c| {
                if let Some(mut stdin) = c.stdin.take() {
                    stdin.write_all(text.as_bytes())?;
                }
                c.wait()
            })
            .map(|s| s.success())
            .unwrap_or(false)
    }
}

fn open_external(url: &str) -> bool {
    #[cfg(windows)]
    {
        Command::new("cmd")
            .args(["/C", "start", "", url])
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn()
            .is_ok()
    }
    #[cfg(target_os = "macos")]
    {
        Command::new("open")
            .arg(url)
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn()
            .is_ok()
    }
    #[cfg(all(unix, not(target_os = "macos")))]
    {
        Command::new("xdg-open")
            .arg(url)
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn()
            .is_ok()
    }
}

fn run_media_player(
    terminal: &mut Terminal<CrosstermBackend<io::Stdout>>,
    bin: &std::path::Path,
    url: &str,
) -> String {
    restore_terminal(terminal);
    let status = Command::new(bin).arg("play").arg(url).status();
    *terminal = match setup_terminal() {
        Ok(t) => t,
        Err(_) => {
            return "Failed to restore terminal after playback".to_string();
        }
    };
    match status {
        Ok(s) if s.success() => format!("Finished playing {}", url),
        Ok(_) => format!("Playback ended for {}", url),
        Err(e) => format!("Failed to launch player: {}", e),
    }
}

fn main() -> io::Result<()> {
    let mut engine = match EngineClient::spawn() {
        Ok(e) => e,
        Err(err) => {
            eprintln!("Igris UI Error: {}", err);
            eprintln!("Make sure `igris.exe` is built or installed in your PATH.");
            std::process::exit(1);
        }
    };

    let stats = format!("[{}]  {}", engine.mode_label(), engine.status());
    let mut app = App::new(stats);

    // Ensure terminal is always restored even on an unexpected panic.
    let orig_hook = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        let _ = disable_raw_mode();
        let mut stdout = io::stdout();
        let _ = execute!(stdout, LeaveAlternateScreen, DisableMouseCapture);
        orig_hook(info);
    }));

    let mut terminal = setup_terminal()?;

    if let Ok(sz) = terminal.size() {
        app.viewport_width = sz.width as i32;
        app.viewport_height = sz.height as i32;
    }

    let args: Vec<String> = std::env::args().skip(1).collect();
    if !args.is_empty() {
        let initial = args.join(" ");
        app.navigate_or_search(&mut engine, &initial, true, false);
    }

    let mut last_sixel_key: Option<(usize, bool, i32, i32, String)> = None;

    while !app.should_quit {
        if let Some(url) = app.pending_play_url.take() {
            let bin = engine.binary_path().clone();
            app.status = run_media_player(&mut terminal, &bin, &url);
            last_sixel_key = None;
            let _ = terminal.clear();
            continue;
        }

        if let Ok(sz) = terminal.size() {
            app.viewport_width = sz.width as i32;
            app.viewport_height = sz.height as i32;
        }

        terminal.draw(|f| ui::render(f, &app))?;

        // Overlay razor-sharp Sixel / Kitty pixels inside the viewport Rect without erasing chrome.
        if app.current().visual_mode && app.mode == Mode::Normal {
            let key = (
                app.active_tab,
                app.show_bookmarks_bar,
                app.viewport_width,
                app.viewport_height,
                app.current().address.clone(),
            );
            if last_sixel_key.as_ref() != Some(&key) {
                if let Some(sixel) = &app.current().visual_sixel {
                    use std::io::Write;
                    let top_row = if app.show_bookmarks_bar { 6 } else { 5 };
                    let mut stdout = io::stdout();
                    let _ = write!(stdout, "\x1b[{};1H{}", top_row, sixel);
                    let _ = stdout.flush();
                    last_sixel_key = Some(key);
                }
            }
        } else {
            last_sixel_key = None;
        }

        if !event::poll(Duration::from_millis(80))? {
            continue;
        }

        match event::read()? {
            Event::Mouse(m) => {
                if app.mode == Mode::Normal {
                    match m.kind {
                        MouseEventKind::ScrollDown => handle_down(&mut app),
                        MouseEventKind::ScrollUp => handle_up(&mut app),
                        _ => {}
                    }
                }
            }
            Event::Key(key) if key.kind == KeyEventKind::Press => {
                let ctrl = key.modifiers.contains(KeyModifiers::CONTROL);
                let alt = key.modifiers.contains(KeyModifiers::ALT);
                let shift = key.modifiers.contains(KeyModifiers::SHIFT);

                // Global shortcuts
                if ctrl && key.code == KeyCode::Char('l') {
                    app.input = app.current().address.clone();
                    app.mode = Mode::AddressBar;
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('t') {
                    app.new_tab();
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('w') {
                    app.close_tab();
                    continue;
                }
                if (ctrl && matches!(key.code, KeyCode::Char('r') | KeyCode::Char('R')))
                    || key.code == KeyCode::F(5)
                {
                    let addr = app.current().address.clone();
                    if !addr.is_empty() {
                        let force = shift
                            || matches!(key.code, KeyCode::Char('R'))
                            || key.code == KeyCode::F(5);
                        app.navigate_or_search(&mut engine, &addr, false, force);
                    }
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('p') {
                    if matches!(app.mode, Mode::Links | Mode::Bookmarks | Mode::History) {
                        if let Some(it) = app.modal_items.get(app.modal_selected) {
                            if !it.target.is_empty() {
                                app.pending_play_url = Some(it.target.clone());
                                app.mode = Mode::Normal;
                                continue;
                            }
                        }
                    }
                    app.request_play_current();
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('s') {
                    let url = app.current().address.clone();
                    match engine.save_page(&url) {
                        Ok(msg) => {
                            app.status = msg;
                            app.engine_stats = format!("[{}]  {}", engine.mode_label(), engine.status());
                        }
                        Err(e) => app.status = e,
                    }
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('d') {
                    let title = app.current().title.clone();
                    let url = app.current().address.clone();
                    if !url.is_empty() {
                        match engine.toggle_bookmark(&title, &url) {
                            Ok(true) => app.status = format!("Bookmarked {}", url),
                            Ok(false) => app.status = format!("Removed bookmark {}", url),
                            Err(e) => app.status = e,
                        }
                        app.engine_stats = format!("[{}]  {}", engine.mode_label(), engine.status());
                    }
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('i') {
                    app.incognito = !app.incognito;
                    app.status = if app.incognito {
                        "Incognito ON (history & cache skipped)".to_string()
                    } else {
                        "Incognito OFF".to_string()
                    };
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('y') {
                    let url = app.current().address.clone();
                    if url.is_empty() {
                        app.status = "No URL to copy".to_string();
                    } else if copy_to_clipboard(&url) {
                        app.status = format!("Copied URL: {}", url);
                    } else {
                        app.status = "Failed to copy URL".to_string();
                    }
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('o') {
                    let url = app.current().address.clone();
                    if url.is_empty() {
                        app.status = "No URL to open".to_string();
                    } else if open_external(&url) {
                        app.status = format!("Opened in system browser: {}", url);
                    } else {
                        app.status = "Failed to open external browser".to_string();
                    }
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('b') {
                    app.open_modal(&mut engine, Mode::Bookmarks);
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('h') {
                    app.open_modal(&mut engine, Mode::History);
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('j') {
                    app.open_modal(&mut engine, Mode::Downloads);
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('k') {
                    app.open_modal(&mut engine, Mode::Cookies);
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('f') {
                    app.input = app.find_query.clone();
                    app.mode = Mode::Find;
                    continue;
                }
                if alt && key.code == KeyCode::Left {
                    app.go_back(&mut engine);
                    continue;
                }
                if alt && key.code == KeyCode::Right {
                    app.go_forward(&mut engine);
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('c') {
                    app.should_quit = true;
                    continue;
                }

                match app.mode {
                    Mode::AddressBar => match key.code {
                        KeyCode::Esc => app.mode = Mode::Normal,
                        KeyCode::Char('u') if ctrl => app.input.clear(),
                        KeyCode::Enter => {
                            let q = app.input.clone();
                            app.navigate_or_search(&mut engine, &q, true, false);
                        }
                        KeyCode::Backspace => {
                            app.input.pop();
                        }
                        KeyCode::Char(c) if !ctrl && !alt => app.input.push(c),
                        _ => {}
                    },
                    Mode::Find => match key.code {
                        KeyCode::Esc => app.mode = Mode::Normal,
                        KeyCode::Char('u') if ctrl => app.input.clear(),
                        KeyCode::Enter => {
                            app.find_query = app.input.clone();
                            app.mode = Mode::Normal;
                            app.status = format!("Find: \"{}\"", app.find_query);
                        }
                        KeyCode::Backspace => {
                            app.input.pop();
                        }
                        KeyCode::Char(c) if !ctrl && !alt => app.input.push(c),
                        _ => {}
                    },
                    Mode::Bookmarks
                    | Mode::History
                    | Mode::Downloads
                    | Mode::Cookies
                    | Mode::Links => match key.code {
                        KeyCode::Esc | KeyCode::Char('q') => app.mode = Mode::Normal,
                        KeyCode::Down | KeyCode::Char('j') => {
                            if app.modal_selected + 1 < app.modal_items.len() {
                                app.modal_selected += 1;
                            }
                        }
                        KeyCode::Up | KeyCode::Char('k') => {
                            app.modal_selected = app.modal_selected.saturating_sub(1);
                        }
                        KeyCode::Enter => {
                            if let Some(it) = app.modal_items.get(app.modal_selected) {
                                let target = it.target.clone();
                                if !target.is_empty()
                                    && matches!(
                                        app.mode,
                                        Mode::Bookmarks | Mode::History | Mode::Links
                                    )
                                {
                                    app.navigate_or_search(&mut engine, &target, true, false);
                                }
                            }
                        }
                        _ => {}
                    },
                    Mode::Help => match key.code {
                        KeyCode::Esc | KeyCode::Char('q') | KeyCode::Char('?') | KeyCode::Enter => {
                            app.mode = Mode::Normal;
                        }
                        _ => {}
                    },
                    Mode::Normal => match key.code {
                        KeyCode::Char('q') => app.should_quit = true,
                        KeyCode::Char('?') => app.mode = Mode::Help,
                        KeyCode::Char('v') => {
                            if !app.current().visual_mode && app.current().visual.is_none() && !app.current().address.is_empty() {
                                app.status = "Rendering visual page inside viewport via Obscura...".to_string();
                                let _ = terminal.draw(|f| ui::render(f, &app));
                            }
                            app.toggle_visual_mode(&mut engine);
                        }
                        KeyCode::Char('B') => {
                            app.show_bookmarks_bar = !app.show_bookmarks_bar;
                            app.status = if app.show_bookmarks_bar {
                                "Bookmarks bar shown".to_string()
                            } else {
                                "Bookmarks bar hidden".to_string()
                            };
                        }
                        KeyCode::Char('r') => {
                            app.reader_mode = !app.reader_mode;
                            app.status = if app.reader_mode {
                                "Reader Mode ON (distraction-free view)".to_string()
                            } else {
                                "Reader Mode OFF".to_string()
                            };
                        }
                        KeyCode::Char('1') => app.navigate_or_search(&mut engine, "https://en.wikipedia.org/wiki/Main_Page", true, false),
                        KeyCode::Char('2') => app.navigate_or_search(&mut engine, "https://news.ycombinator.com", true, false),
                        KeyCode::Char('3') => app.navigate_or_search(&mut engine, "https://github.com/explore", true, false),
                        KeyCode::Char('4') => app.navigate_or_search(&mut engine, "https://html.duckduckgo.com/html/", true, false),
                        KeyCode::Char('5') => app.navigate_or_search(&mut engine, "https://www.youtube.com/results?search_query=trending", true, false),
                        KeyCode::Char('6') => app.navigate_or_search(&mut engine, "https://example.com", true, false),
                        KeyCode::Char('n') => app.cycle_link(true),
                        KeyCode::Char('p') => app.cycle_link(false),
                        KeyCode::Char('l') => app.open_modal(&mut engine, Mode::Links),
                        KeyCode::Tab => app.next_tab(),
                        KeyCode::BackTab => app.prev_tab(),
                        KeyCode::Down | KeyCode::Char('j') => handle_down(&mut app),
                        KeyCode::Up | KeyCode::Char('k') => handle_up(&mut app),
                        KeyCode::PageDown => {
                            for _ in 0..10 {
                                handle_down(&mut app);
                            }
                        }
                        KeyCode::PageUp => {
                            for _ in 0..10 {
                                handle_up(&mut app);
                            }
                        }
                        KeyCode::Char('g') | KeyCode::Home => {
                            app.current_mut().scroll = 0;
                            app.current_mut().selected = 0;
                        }
                        KeyCode::Char('G') | KeyCode::End => {
                            let tab = app.current_mut();
                            match &tab.content {
                                TabContent::Search(r) => {
                                    if !r.is_empty() {
                                        tab.selected = r.len() - 1;
                                    }
                                }
                                TabContent::Page(page) => {
                                    tab.scroll = page.lines.len().saturating_sub(15);
                                }
                                _ => {}
                            }
                        }
                        KeyCode::Enter => app.open_selected(&mut engine),
                        _ => {}
                    },
                }
            }
            _ => {}
        }
    }

    restore_terminal(&mut terminal);
    Ok(())
}

fn handle_down(app: &mut App) {
    let tab = app.current_mut();
    match &tab.content {
        TabContent::Search(r) => {
            if tab.selected + 1 < r.len() {
                tab.selected += 1;
            }
        }
        TabContent::Page(page) => {
            if tab.scroll + 1 < page.lines.len() {
                tab.scroll += 1;
            }
        }
        _ => {}
    }
}

fn handle_up(app: &mut App) {
    let tab = app.current_mut();
    match &tab.content {
        TabContent::Search(_) => {
            tab.selected = tab.selected.saturating_sub(1);
        }
        TabContent::Page(_) => {
            tab.scroll = tab.scroll.saturating_sub(1);
        }
        _ => {}
    }
}

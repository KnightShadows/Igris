mod app;
mod engine;
mod ui;

use std::io;
use std::process::Command;
use std::time::Duration;

use app::{App, Mode, TabContent};
use crossterm::event::{self, DisableMouseCapture, EnableMouseCapture, Event, KeyCode, KeyEventKind, KeyModifiers, MouseEventKind};
use crossterm::execute;
use crossterm::terminal::{disable_raw_mode, enable_raw_mode, EnterAlternateScreen, LeaveAlternateScreen};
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

fn run_media_player(terminal: &mut Terminal<CrosstermBackend<io::Stdout>>, bin: &std::path::Path, url: &str) -> String {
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
    let mut terminal = setup_terminal()?;

    // Optional initial URL/query passed as CLI args
    let args: Vec<String> = std::env::args().skip(1).collect();
    if !args.is_empty() {
        let initial = args.join(" ");
        app.navigate_or_search(&mut engine, &initial, true);
    }

    while !app.should_quit {
        if let Some(url) = app.pending_play_url.take() {
            let bin = engine.binary_path().clone();
            app.status = run_media_player(&mut terminal, &bin, &url);
            let _ = terminal.clear();
            continue;
        }

        terminal.draw(|f| ui::render(f, &app))?;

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
                if ctrl && key.code == KeyCode::Char('r') {
                    let addr = app.current().address.clone();
                    if !addr.is_empty() {
                        app.navigate_or_search(&mut engine, &addr, false);
                    }
                    continue;
                }
                if ctrl && key.code == KeyCode::Char('p') {
                    app.request_play_current();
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
                        KeyCode::Enter => {
                            let q = app.input.clone();
                            app.navigate_or_search(&mut engine, &q, true);
                        }
                        KeyCode::Backspace => {
                            app.input.pop();
                        }
                        KeyCode::Char(c) if !ctrl && !alt => app.input.push(c),
                        _ => {}
                    },
                    Mode::Find => match key.code {
                        KeyCode::Esc => app.mode = Mode::Normal,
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
                    Mode::Bookmarks | Mode::History | Mode::Downloads => match key.code {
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
                                if !target.is_empty() {
                                    app.navigate_or_search(&mut engine, &target, true);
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
                        KeyCode::Char('g') => {
                            app.current_mut().scroll = 0;
                            app.current_mut().selected = 0;
                        }
                        KeyCode::Char('G') => {
                            let tab = app.current_mut();
                            match &tab.content {
                                TabContent::Search(r) => {
                                    if !r.is_empty() {
                                        tab.selected = r.len() - 1;
                                    }
                                }
                                TabContent::Page(lines) => {
                                    tab.scroll = lines.len().saturating_sub(15);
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
        TabContent::Page(lines) => {
            if tab.scroll + 1 < lines.len() {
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

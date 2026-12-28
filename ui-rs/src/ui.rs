use ratatui::layout::{Alignment, Constraint, Direction, Layout, Rect};
use ratatui::style::{Color, Modifier, Style};
use ratatui::text::{Line, Span};
use ratatui::widgets::{Block, Borders, Clear, List, ListItem, Paragraph, Wrap};
use ratatui::Frame;

use crate::app::{App, Mode, TabContent};

// Solo Leveling Obsidian & Blood-Red Palette
const BG_OBSIDIAN: Color = Color::Rgb(13, 14, 19);
const BG_CHROME: Color = Color::Rgb(22, 24, 34);
const BG_CARD: Color = Color::Rgb(20, 22, 31);
const BG_CARD_ACTIVE: Color = Color::Rgb(34, 24, 32);
const ACCENT_RED: Color = Color::Rgb(185, 42, 56);
const ACCENT_CRIMSON: Color = Color::Rgb(225, 65, 80);
const TEXT_PRIMARY: Color = Color::Rgb(236, 239, 244);
const TEXT_MUTED: Color = Color::Rgb(138, 145, 165);
const TEXT_GREEN: Color = Color::Rgb(52, 211, 153);
const TEXT_CYAN: Color = Color::Rgb(103, 232, 249);
const BORDER_DIM: Color = Color::Rgb(45, 49, 66);

pub fn render(f: &mut Frame, app: &App) {
    let area = f.area();
    f.render_widget(Block::default().style(Style::default().bg(BG_OBSIDIAN)), area);

    let chunks = Layout::default()
        .direction(Direction::Vertical)
        .constraints([
            Constraint::Length(1), // Tab strip
            Constraint::Length(3), // Navigation / omnibox bar
            Constraint::Min(5),    // Main viewport
            Constraint::Length(1), // Bottom keybind bar
            Constraint::Length(1), // Status bar
        ])
        .split(area);

    render_tab_strip(f, app, chunks[0]);
    render_nav_bar(f, app, chunks[1]);
    render_viewport(f, app, chunks[2]);
    render_keybar(f, app, chunks[3]);
    render_status_bar(f, app, chunks[4]);

    match app.mode {
        Mode::Bookmarks => render_modal(f, " Bookmarks (Enter: Open | Esc: Close) ", app, area),
        Mode::History => render_modal(f, " History (Enter: Open | Esc: Close) ", app, area),
        Mode::Downloads => render_modal(f, " Downloads (Esc: Close) ", app, area),
        Mode::Help => render_help_modal(f, area),
        _ => {}
    }
}

fn render_tab_strip(f: &mut Frame, app: &App, area: Rect) {
    let mut spans = Vec::new();
    spans.push(Span::styled(
        " IGRIS ",
        Style::default()
            .bg(ACCENT_RED)
            .fg(Color::White)
            .add_modifier(Modifier::BOLD),
    ));
    spans.push(Span::styled(" ", Style::default().bg(BG_CHROME)));

    for (i, tab) in app.tabs.iter().enumerate() {
        let mut t = tab.title.clone();
        if t.chars().count() > 20 {
            t = t.chars().take(19).collect::<String>() + "…";
        }
        let style = if i == app.active_tab {
            Style::default()
                .bg(BG_OBSIDIAN)
                .fg(TEXT_PRIMARY)
                .add_modifier(Modifier::BOLD)
        } else {
            Style::default().bg(BG_CHROME).fg(TEXT_MUTED)
        };
        let marker = if i == app.active_tab { "│ " } else { "  " };
        spans.push(Span::styled(
            format!("{}{}  ", marker, t),
            if i == app.active_tab {
                style.fg(TEXT_PRIMARY)
            } else {
                style
            },
        ));
    }
    spans.push(Span::styled(
        " + ",
        Style::default().bg(BG_CHROME).fg(TEXT_MUTED),
    ));

    let bar = Paragraph::new(Line::from(spans)).style(Style::default().bg(BG_CHROME));
    f.render_widget(bar, area);
}

fn render_nav_bar(f: &mut Frame, app: &App, area: Rect) {
    let focused = app.mode == Mode::AddressBar || app.mode == Mode::Find;
    let border_color = if focused { ACCENT_CRIMSON } else { BORDER_DIM };

    let badge = if app.mode == Mode::Find {
        " FIND "
    } else if app.current().is_video_url() {
        " MEDIA "
    } else if App::looks_like_url(&app.current().address) {
        " WEB "
    } else {
        " DDG "
    };

    let display_text = if app.mode == Mode::AddressBar || app.mode == Mode::Find {
        format!("{}_", app.input)
    } else if app.current().address.is_empty() {
        "Search DuckDuckGo or enter URL (Ctrl+L)...".to_string()
    } else {
        app.current().address.clone()
    };

    let text_style = if focused {
        Style::default().fg(TEXT_PRIMARY)
    } else if app.current().address.is_empty() {
        Style::default().fg(TEXT_MUTED)
    } else {
        Style::default().fg(TEXT_CYAN)
    };

    let nav_chunks = Layout::default()
        .direction(Direction::Horizontal)
        .constraints([
            Constraint::Length(9),
            Constraint::Min(10),
            Constraint::Length(9),
        ])
        .split(area);

    let arrows = Paragraph::new(" <  >  R ")
        .style(Style::default().bg(BG_CHROME).fg(TEXT_MUTED))
        .alignment(Alignment::Center)
        .block(
            Block::default()
                .borders(Borders::ALL)
                .border_style(Style::default().fg(BORDER_DIM))
                .style(Style::default().bg(BG_CHROME)),
        );
    f.render_widget(arrows, nav_chunks[0]);

    let omnibox = Paragraph::new(Line::from(vec![
        Span::styled(
            if app.mode == Mode::Find { " / " } else { " @ " },
            Style::default().fg(ACCENT_CRIMSON).add_modifier(Modifier::BOLD),
        ),
        Span::styled(display_text, text_style),
    ]))
    .block(
        Block::default()
            .borders(Borders::ALL)
            .border_style(Style::default().fg(border_color))
            .style(Style::default().bg(BG_CHROME)),
    );
    f.render_widget(omnibox, nav_chunks[1]);

    let badge_widget = Paragraph::new(badge)
        .style(
            Style::default()
                .bg(ACCENT_RED)
                .fg(Color::White)
                .add_modifier(Modifier::BOLD),
        )
        .alignment(Alignment::Center)
        .block(
            Block::default()
                .borders(Borders::ALL)
                .border_style(Style::default().fg(ACCENT_RED))
                .style(Style::default().bg(ACCENT_RED)),
        );
    f.render_widget(badge_widget, nav_chunks[2]);
}

fn render_viewport(f: &mut Frame, app: &App, area: Rect) {
    let tab = app.current();
    match &tab.content {
        TabContent::Home => render_home(f, app, area),
        TabContent::Search(results) => render_search(f, results, tab.selected, area),
        TabContent::Page(lines) => render_page(f, &tab.title, &tab.address, lines, tab.scroll, &app.find_query, area),
        TabContent::Error(err) => {
            let p = Paragraph::new(vec![
                Line::from(""),
                Line::from(Span::styled(
                    "  Could not load page",
                    Style::default().fg(ACCENT_CRIMSON).add_modifier(Modifier::BOLD),
                )),
                Line::from(""),
                Line::from(Span::styled(format!("  {}", err), Style::default().fg(TEXT_PRIMARY))),
            ])
            .wrap(Wrap { trim: false })
            .style(Style::default().bg(BG_OBSIDIAN));
            f.render_widget(p, area);
        }
    }
}

fn render_home(f: &mut Frame, app: &App, area: Rect) {
    let lines = vec![
        Line::from(""),
        Line::from(""),
        Line::from(Span::styled(
            "   ██╗ ██████╗ ██████╗ ██╗███████╗",
            Style::default().fg(ACCENT_CRIMSON).add_modifier(Modifier::BOLD),
        )),
        Line::from(Span::styled(
            "   ██║██╔════╝ ██╔══██╗██║██╔════╝",
            Style::default().fg(ACCENT_RED).add_modifier(Modifier::BOLD),
        )),
        Line::from(Span::styled(
            "   ██║██║  ███╗██████╔╝██║███████╗",
            Style::default().fg(ACCENT_RED).add_modifier(Modifier::BOLD),
        )),
        Line::from(Span::styled(
            "   ██║██║   ██║██╔══██╗██║╚════██║",
            Style::default().fg(Color::Rgb(150, 35, 48)).add_modifier(Modifier::BOLD),
        )),
        Line::from(Span::styled(
            "   ██║╚██████╔╝██║  ██║██║███████║",
            Style::default().fg(Color::Rgb(120, 28, 40)).add_modifier(Modifier::BOLD),
        )),
        Line::from(Span::styled(
            "   ╚═╝ ╚═════╝ ╚═╝  ╚═╝╚═╝╚══════╝",
            Style::default().fg(Color::Rgb(95, 22, 32)).add_modifier(Modifier::BOLD),
        )),
        Line::from(""),
        Line::from(vec![
            Span::styled("   UI: ", Style::default().fg(TEXT_MUTED)),
            Span::styled("Rust (Ratatui + Crossterm)", Style::default().fg(TEXT_GREEN).add_modifier(Modifier::BOLD)),
            Span::styled("   │   Engine: ", Style::default().fg(TEXT_MUTED)),
            Span::styled("C++20 (Beru + SQLite + WinHTTP)", Style::default().fg(TEXT_CYAN).add_modifier(Modifier::BOLD)),
        ]),
        Line::from(""),
        Line::from(Span::styled(
            "   Quick Start",
            Style::default().fg(TEXT_PRIMARY).add_modifier(Modifier::BOLD),
        )),
        Line::from(vec![
            Span::styled("   • ", Style::default().fg(ACCENT_CRIMSON)),
            Span::styled("Type a query (e.g. ", Style::default().fg(TEXT_MUTED)),
            Span::styled("rust ratatui", Style::default().fg(TEXT_PRIMARY)),
            Span::styled(") to search DuckDuckGo", Style::default().fg(TEXT_MUTED)),
        ]),
        Line::from(vec![
            Span::styled("   • ", Style::default().fg(ACCENT_CRIMSON)),
            Span::styled("Type a URL (e.g. ", Style::default().fg(TEXT_MUTED)),
            Span::styled("youtube.com/watch?v=...", Style::default().fg(TEXT_PRIMARY)),
            Span::styled(") and press ", Style::default().fg(TEXT_MUTED)),
            Span::styled("Ctrl+P", Style::default().fg(TEXT_GREEN).add_modifier(Modifier::BOLD)),
            Span::styled(" to play with sound", Style::default().fg(TEXT_MUTED)),
        ]),
        Line::from(vec![
            Span::styled("   • ", Style::default().fg(ACCENT_CRIMSON)),
            Span::styled("Press ", Style::default().fg(TEXT_MUTED)),
            Span::styled("?", Style::default().fg(TEXT_PRIMARY).add_modifier(Modifier::BOLD)),
            Span::styled(" for all shortcuts", Style::default().fg(TEXT_MUTED)),
        ]),
        Line::from(""),
        Line::from(Span::styled(
            format!("   {}", app.engine_stats),
            Style::default().fg(BORDER_DIM),
        )),
    ];

    let p = Paragraph::new(lines)
        .style(Style::default().bg(BG_OBSIDIAN))
        .wrap(Wrap { trim: false });
    f.render_widget(p, area);
}

fn render_search(f: &mut Frame, results: &[crate::engine::SearchResult], selected: usize, area: Rect) {
    if results.is_empty() {
        let empty = Paragraph::new("\n  No search results found.")
            .style(Style::default().bg(BG_OBSIDIAN).fg(TEXT_MUTED));
        f.render_widget(empty, area);
        return;
    }

    let card_h = 4u16;
    let visible = (area.height / card_h).max(1) as usize;
    let start = if selected >= visible { selected - visible + 1 } else { 0 };
    let end = (start + visible).min(results.len());

    let mut y = area.y;
    for (idx, r) in results.iter().enumerate().take(end).skip(start) {
        let is_sel = idx == selected;
        let rect = Rect {
            x: area.x.saturating_add(1),
            y,
            width: area.width.saturating_sub(2),
            height: card_h.min(area.bottom().saturating_sub(y)),
        };
        if rect.height < 2 {
            break;
        }
        let bg = if is_sel { BG_CARD_ACTIVE } else { BG_CARD };
        let bcol = if is_sel { ACCENT_CRIMSON } else { BORDER_DIM };
        let snip = if r.snippet.chars().count() > rect.width.saturating_sub(4) as usize {
            r.snippet
                .chars()
                .take(rect.width.saturating_sub(5) as usize)
                .collect::<String>()
                + "…"
        } else {
            r.snippet.clone()
        };

        let block = Block::default()
            .borders(Borders::ALL)
            .border_style(Style::default().fg(bcol))
            .style(Style::default().bg(bg));
        let card = Paragraph::new(vec![
            Line::from(vec![
                Span::styled(
                    format!("[{}] ", r.index),
                    Style::default().fg(ACCENT_CRIMSON).add_modifier(Modifier::BOLD),
                ),
                Span::styled(
                    r.title.clone(),
                    Style::default().fg(TEXT_PRIMARY).add_modifier(Modifier::BOLD),
                ),
            ]),
            Line::from(Span::styled(
                if snip.is_empty() { r.url.clone() } else { format!("{}  —  {}", r.url, snip) },
                Style::default().fg(if is_sel { TEXT_CYAN } else { TEXT_GREEN }),
            )),
        ])
        .block(block);
        f.render_widget(card, rect);
        y += card_h;
    }
}

fn render_page(
    f: &mut Frame,
    title: &str,
    url: &str,
    lines: &[String],
    scroll: usize,
    find_query: &str,
    area: Rect,
) {
    let mut rendered = Vec::new();
    rendered.push(Line::from(Span::styled(
        format!("  {}", title),
        Style::default().fg(TEXT_PRIMARY).add_modifier(Modifier::BOLD),
    )));
    rendered.push(Line::from(Span::styled(
        format!("  {}", url),
        Style::default().fg(TEXT_GREEN),
    )));
    rendered.push(Line::from(Span::styled(
        "  ".to_string() + &"─".repeat(area.width.saturating_sub(4) as usize),
        Style::default().fg(BORDER_DIM),
    )));

    let fq = find_query.to_lowercase();
    let max_lines = area.height.saturating_sub(3) as usize;
    for line in lines.iter().skip(scroll).take(max_lines.max(1)) {
        let hit = !fq.is_empty() && line.to_lowercase().contains(&fq);
        let style = if hit {
            Style::default()
                .bg(Color::Rgb(80, 35, 35))
                .fg(Color::White)
                .add_modifier(Modifier::BOLD)
        } else if line.trim_start().starts_with('[') {
            Style::default().fg(TEXT_CYAN)
        } else {
            Style::default().fg(TEXT_PRIMARY)
        };
        rendered.push(Line::from(Span::styled(format!("  {}", line), style)));
    }

    let p = Paragraph::new(rendered)
        .style(Style::default().bg(BG_OBSIDIAN))
        .wrap(Wrap { trim: false });
    f.render_widget(p, area);
}

fn render_keybar(f: &mut Frame, _app: &App, area: Rect) {
    let keys = [
        ("Ctrl+L", "URL"),
        ("Ctrl+T", "New Tab"),
        ("Ctrl+W", "Close"),
        ("Ctrl+P", "Play"),
        ("Ctrl+B", "Marks"),
        ("Ctrl+H", "Hist"),
        ("Ctrl+F", "Find"),
        ("?", "Help"),
        ("q", "Quit"),
    ];
    let mut spans = Vec::new();
    for (k, v) in keys {
        spans.push(Span::styled(
            format!(" {} ", k),
            Style::default()
                .bg(BG_CHROME)
                .fg(TEXT_PRIMARY)
                .add_modifier(Modifier::BOLD),
        ));
        spans.push(Span::styled(
            format!(" {} ", v),
            Style::default().bg(BG_CHROME).fg(TEXT_MUTED),
        ));
    }
    f.render_widget(
        Paragraph::new(Line::from(spans)).style(Style::default().bg(BG_CHROME)),
        area,
    );
}

fn render_status_bar(f: &mut Frame, app: &App, area: Rect) {
    let bar = Paragraph::new(Line::from(vec![
        Span::styled(
            " ● ",
            Style::default().bg(ACCENT_RED).fg(Color::White),
        ),
        Span::styled(
            format!(" {} ", app.status),
            Style::default().bg(ACCENT_RED).fg(Color::White),
        ),
    ]))
    .style(Style::default().bg(ACCENT_RED));
    f.render_widget(bar, area);
}

fn render_modal(f: &mut Frame, title: &str, app: &App, area: Rect) {
    let rect = centered_rect(76, 70, area);
    f.render_widget(Clear, rect);

    let items: Vec<ListItem> = if app.modal_items.is_empty() {
        vec![ListItem::new("  (empty)").style(Style::default().fg(TEXT_MUTED))]
    } else {
        app.modal_items
            .iter()
            .enumerate()
            .map(|(i, it)| {
                let text = if it.target.is_empty() {
                    format!("  {}", it.label)
                } else {
                    format!("  {}  ->  {}", it.label, it.target)
                };
                let style = if i == app.modal_selected {
                    Style::default()
                        .bg(ACCENT_RED)
                        .fg(Color::White)
                        .add_modifier(Modifier::BOLD)
                } else {
                    Style::default().fg(TEXT_PRIMARY)
                };
                ListItem::new(text).style(style)
            })
            .collect()
    };

    let list = List::new(items).block(
        Block::default()
            .title(title)
            .borders(Borders::ALL)
            .border_style(Style::default().fg(ACCENT_CRIMSON))
            .style(Style::default().bg(BG_CHROME)),
    );
    f.render_widget(list, rect);
}

fn render_help_modal(f: &mut Frame, area: Rect) {
    let rect = centered_rect(64, 68, area);
    f.render_widget(Clear, rect);
    let lines = vec![
        Line::from(""),
        Line::from(Span::styled("  Navigation", Style::default().fg(ACCENT_CRIMSON).add_modifier(Modifier::BOLD))),
        Line::from("    Ctrl+L          Focus address / search bar"),
        Line::from("    Enter           Navigate / open selected result"),
        Line::from("    Alt+Left/Right  Back / Forward"),
        Line::from("    Ctrl+R          Reload current page"),
        Line::from("    Up / Down / j k Scroll or select result"),
        Line::from("    g / G           Top / Bottom of page"),
        Line::from(""),
        Line::from(Span::styled("  Tabs & Tools", Style::default().fg(ACCENT_CRIMSON).add_modifier(Modifier::BOLD))),
        Line::from("    Ctrl+T / Ctrl+W New tab / Close tab"),
        Line::from("    Tab / Shift+Tab Next / Previous tab"),
        Line::from("    Ctrl+B          Bookmarks"),
        Line::from("    Ctrl+H          History"),
        Line::from("    Ctrl+J          Downloads"),
        Line::from("    Ctrl+F          Find in page"),
        Line::from("    Ctrl+P          Play video/audio in terminal (with sound)"),
        Line::from("    Esc / q         Close modal / Quit"),
    ];
    let p = Paragraph::new(lines).block(
        Block::default()
            .title(" Igris Browser Help (Esc to close) ")
            .borders(Borders::ALL)
            .border_style(Style::default().fg(ACCENT_CRIMSON))
            .style(Style::default().bg(BG_CHROME).fg(TEXT_PRIMARY)),
    );
    f.render_widget(p, rect);
}

fn centered_rect(percent_x: u16, percent_y: u16, r: Rect) -> Rect {
    let popup_layout = Layout::default()
        .direction(Direction::Vertical)
        .constraints([
            Constraint::Percentage((100 - percent_y) / 2),
            Constraint::Percentage(percent_y),
            Constraint::Percentage((100 - percent_y) / 2),
        ])
        .split(r);

    Layout::default()
        .direction(Direction::Horizontal)
        .constraints([
            Constraint::Percentage((100 - percent_x) / 2),
            Constraint::Percentage(percent_x),
            Constraint::Percentage((100 - percent_x) / 2),
        ])
        .split(popup_layout[1])[1]
}

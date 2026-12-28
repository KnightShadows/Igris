use ratatui::layout::{Alignment, Constraint, Direction, Layout, Rect};
use ratatui::style::{Color, Modifier, Style};
use ratatui::text::{Line, Span};
use ratatui::widgets::{Block, Borders, Clear, List, ListItem, Paragraph, Wrap};
use ratatui::Frame;

use crate::app::{App, Mode, TabContent};
use crate::engine::{LineKind, PageData};

// Solo Leveling Obsidian & Blood-Red Palette
const BG_OBSIDIAN: Color = Color::Rgb(13, 14, 19);
const BG_CHROME: Color = Color::Rgb(22, 24, 34);
const BG_CARD: Color = Color::Rgb(20, 22, 31);
const BG_CARD_ACTIVE: Color = Color::Rgb(34, 24, 32);
const BG_CODE: Color = Color::Rgb(24, 27, 38);
const ACCENT_RED: Color = Color::Rgb(185, 42, 56);
const ACCENT_CRIMSON: Color = Color::Rgb(225, 65, 80);
const ACCENT_PURPLE: Color = Color::Rgb(139, 92, 246);
const TEXT_PRIMARY: Color = Color::Rgb(236, 239, 244);
const TEXT_MUTED: Color = Color::Rgb(138, 145, 165);
const TEXT_GREEN: Color = Color::Rgb(52, 211, 153);
const TEXT_CYAN: Color = Color::Rgb(103, 232, 249);
const TEXT_AMBER: Color = Color::Rgb(251, 191, 36);
const BORDER_DIM: Color = Color::Rgb(45, 49, 66);

pub fn render(f: &mut Frame, app: &App) {
    let area = f.area();
    f.render_widget(Block::default().style(Style::default().bg(BG_OBSIDIAN)), area);

    let constraints = if app.show_bookmarks_bar {
        vec![
            Constraint::Length(1), // Tab strip
            Constraint::Length(3), // Navigation / omnibox bar
            Constraint::Length(1), // Firefox-style Bookmarks bar
            Constraint::Min(5),    // Main viewport
            Constraint::Length(1), // Bottom keybind bar
            Constraint::Length(1), // Status bar
        ]
    } else {
        vec![
            Constraint::Length(1),
            Constraint::Length(3),
            Constraint::Min(5),
            Constraint::Length(1),
            Constraint::Length(1),
        ]
    };

    let chunks = Layout::default()
        .direction(Direction::Vertical)
        .constraints(constraints)
        .split(area);

    render_tab_strip(f, app, chunks[0]);
    render_nav_bar(f, app, chunks[1]);
    if app.show_bookmarks_bar {
        render_bookmarks_bar(f, app, chunks[2]);
        render_viewport(f, app, chunks[3]);
        render_keybar(f, app, chunks[4]);
        render_status_bar(f, app, chunks[5]);
    } else {
        render_viewport(f, app, chunks[2]);
        render_keybar(f, app, chunks[3]);
        render_status_bar(f, app, chunks[4]);
    }

    match app.mode {
        Mode::Bookmarks => render_modal(f, " Bookmarks (Enter: Open | Esc: Close) ", app, area),
        Mode::History => render_modal(f, " History (Enter: Open | Esc: Close) ", app, area),
        Mode::Downloads => render_modal(f, " Downloads (Esc: Close) ", app, area),
        Mode::Cookies => render_modal(f, " Cookies (Esc: Close) ", app, area),
        Mode::Links => render_modal(
            f,
            " Page Links (Enter: Open | Ctrl+P: Play | Esc: Close) ",
            app,
            area,
        ),
        Mode::Help => render_help_modal(f, area),
        _ => {}
    }
}

fn render_tab_strip(f: &mut Frame, app: &App, area: Rect) {
    let mut spans = Vec::new();
    let brand_bg = if app.incognito { ACCENT_PURPLE } else { ACCENT_RED };
    let brand_label = if app.incognito { " INCOG " } else { " IGRIS " };
    spans.push(Span::styled(
        brand_label,
        Style::default()
            .bg(brand_bg)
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
        spans.push(Span::styled(format!("{}{}  ", marker, t), style));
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
    let border_color = if focused {
        if app.incognito {
            ACCENT_PURPLE
        } else {
            ACCENT_CRIMSON
        }
    } else {
        BORDER_DIM
    };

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
            Style::default()
                .fg(if app.incognito {
                    ACCENT_PURPLE
                } else {
                    ACCENT_CRIMSON
                })
                .add_modifier(Modifier::BOLD),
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

    let badge_bg = if app.incognito { ACCENT_PURPLE } else { ACCENT_RED };
    let badge_widget = Paragraph::new(badge)
        .style(
            Style::default()
                .bg(badge_bg)
                .fg(Color::White)
                .add_modifier(Modifier::BOLD),
        )
        .alignment(Alignment::Center)
        .block(
            Block::default()
                .borders(Borders::ALL)
                .border_style(Style::default().fg(badge_bg))
                .style(Style::default().bg(badge_bg)),
        );
    f.render_widget(badge_widget, nav_chunks[2]);
}

fn render_bookmarks_bar(f: &mut Frame, app: &App, area: Rect) {
    let pins = [
        ("1", "Wikipedia"),
        ("2", "Hacker News"),
        ("3", "GitHub"),
        ("4", "DuckDuckGo"),
        ("5", "YouTube"),
        ("6", "Example"),
    ];
    let mut spans = vec![Span::styled(
        " ★ ",
        Style::default().bg(BG_CHROME).fg(TEXT_AMBER),
    )];
    for (num, label) in pins {
        spans.push(Span::styled(
            format!("[{}] ", num),
            Style::default()
                .bg(BG_CHROME)
                .fg(ACCENT_CRIMSON)
                .add_modifier(Modifier::BOLD),
        ));
        spans.push(Span::styled(
            format!("{}   ", label),
            Style::default().bg(BG_CHROME).fg(TEXT_MUTED),
        ));
    }
    if app.reader_mode {
        spans.push(Span::styled(
            " [READER] ",
            Style::default()
                .bg(BG_CODE)
                .fg(TEXT_GREEN)
                .add_modifier(Modifier::BOLD),
        ));
    }
    f.render_widget(
        Paragraph::new(Line::from(spans)).style(Style::default().bg(BG_CHROME)),
        area,
    );
}

fn render_viewport(f: &mut Frame, app: &App, area: Rect) {
    let tab = app.current();
    if tab.visual_mode {
        if tab.visual_sixel.is_some() {
            // Clear viewport area; main loop overlays the crisp Sixel/Kitty stream at this Rect.
            f.render_widget(Block::default().style(Style::default().bg(BG_OBSIDIAN)), area);
            return;
        }
        if let Some(frame) = &tab.visual {
            render_visual_frame(f, frame, area);
            return;
        }
    }
    match &tab.content {
        TabContent::Home => render_home(f, app, area),
        TabContent::Search(results) => render_search(f, results, tab.selected, area),
        TabContent::Page(page) => {
            render_page(f, page, tab.scroll, tab.active_link, &app.find_query, app.reader_mode, area)
        }
        TabContent::Error(err) => {
            let p = Paragraph::new(vec![
                Line::from(""),
                Line::from(Span::styled(
                    "  Could not load page",
                    Style::default()
                        .fg(ACCENT_CRIMSON)
                        .add_modifier(Modifier::BOLD),
                )),
                Line::from(""),
                Line::from(Span::styled(
                    format!("  {}", err),
                    Style::default().fg(TEXT_PRIMARY),
                )),
            ])
            .wrap(Wrap { trim: false })
            .style(Style::default().bg(BG_OBSIDIAN));
            f.render_widget(p, area);
        }
    }
}

fn render_visual_frame(f: &mut Frame, frame: &crate::engine::VisualFrame, area: Rect) {
    let w = frame.width;
    let h = frame.height;
    let rows = (h / 2).min(area.height as usize);
    let cols = w.min(area.width as usize);
    let left_pad = area.width.saturating_sub(cols as u16) / 2;

    let mut lines = Vec::with_capacity(rows);
    for ry in 0..rows {
        let mut spans = Vec::with_capacity(cols + 1);
        if left_pad > 0 {
            spans.push(Span::styled(
                " ".repeat(left_pad as usize),
                Style::default().bg(BG_OBSIDIAN),
            ));
        }
        let y_top = ry * 2;
        let y_bot = (y_top + 1).min(h - 1);
        for x in 0..cols {
            let ti = (y_top * w + x) * 3;
            let bi = (y_bot * w + x) * 3;
            let fg = Color::Rgb(frame.rgb[ti], frame.rgb[ti + 1], frame.rgb[ti + 2]);
            let bg = Color::Rgb(frame.rgb[bi], frame.rgb[bi + 1], frame.rgb[bi + 2]);
            spans.push(Span::styled("▀", Style::default().fg(fg).bg(bg)));
        }
        lines.push(Line::from(spans));
    }

    let p = Paragraph::new(lines).style(Style::default().bg(BG_OBSIDIAN));
    f.render_widget(p, area);
}

fn render_home(f: &mut Frame, app: &App, area: Rect) {
    let lines = vec![
        Line::from(""),
        Line::from(Span::styled(
            "   ██╗ ██████╗ ██████╗ ██╗███████╗",
            Style::default()
                .fg(ACCENT_CRIMSON)
                .add_modifier(Modifier::BOLD),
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
            Style::default()
                .fg(Color::Rgb(150, 35, 48))
                .add_modifier(Modifier::BOLD),
        )),
        Line::from(Span::styled(
            "   ██║╚██████╔╝██║  ██║██║███████║",
            Style::default()
                .fg(Color::Rgb(120, 28, 40))
                .add_modifier(Modifier::BOLD),
        )),
        Line::from(Span::styled(
            "   ╚═╝ ╚═════╝ ╚═╝  ╚═╝╚═╝╚══════╝",
            Style::default()
                .fg(Color::Rgb(95, 22, 32))
                .add_modifier(Modifier::BOLD),
        )),
        Line::from(""),
        Line::from(vec![
            Span::styled("   UI: ", Style::default().fg(TEXT_MUTED)),
            Span::styled(
                "Rust (Ratatui)",
                Style::default().fg(TEXT_GREEN).add_modifier(Modifier::BOLD),
            ),
            Span::styled("   │   Engine: ", Style::default().fg(TEXT_MUTED)),
            Span::styled(
                "C++20 Beru (SQLite + WinHTTP + FFI)",
                Style::default().fg(TEXT_CYAN).add_modifier(Modifier::BOLD),
            ),
        ]),
        Line::from(""),
        Line::from(Span::styled(
            "   Full Browser Controls",
            Style::default()
                .fg(TEXT_PRIMARY)
                .add_modifier(Modifier::BOLD),
        )),
        Line::from(vec![
            Span::styled("   • ", Style::default().fg(ACCENT_CRIMSON)),
            Span::styled("1-6 ", Style::default().fg(TEXT_AMBER).add_modifier(Modifier::BOLD)),
            Span::styled("Speed Dial bookmarks  │  ", Style::default().fg(TEXT_MUTED)),
            Span::styled("r ", Style::default().fg(TEXT_GREEN).add_modifier(Modifier::BOLD)),
            Span::styled("Reader Mode  │  ", Style::default().fg(TEXT_MUTED)),
            Span::styled("n / p / l ", Style::default().fg(TEXT_CYAN)),
            Span::styled("links", Style::default().fg(TEXT_MUTED)),
        ]),
        Line::from(vec![
            Span::styled("   • ", Style::default().fg(ACCENT_CRIMSON)),
            Span::styled("Ctrl+S ", Style::default().fg(TEXT_GREEN)),
            Span::styled("save page  │  ", Style::default().fg(TEXT_MUTED)),
            Span::styled("Ctrl+D ", Style::default().fg(TEXT_GREEN)),
            Span::styled("bookmark  │  ", Style::default().fg(TEXT_MUTED)),
            Span::styled("Ctrl+I ", Style::default().fg(ACCENT_PURPLE)),
            Span::styled("incognito", Style::default().fg(TEXT_MUTED)),
        ]),
        Line::from(vec![
            Span::styled("   • ", Style::default().fg(ACCENT_CRIMSON)),
            Span::styled("Ctrl+P ", Style::default().fg(TEXT_AMBER)),
            Span::styled("play video/audio with sound  │  ", Style::default().fg(TEXT_MUTED)),
            Span::styled("Ctrl+Y / Ctrl+O ", Style::default().fg(TEXT_PRIMARY)),
            Span::styled("copy / open URL", Style::default().fg(TEXT_MUTED)),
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

fn render_search(
    f: &mut Frame,
    results: &[crate::engine::SearchResult],
    selected: usize,
    area: Rect,
) {
    if results.is_empty() {
        let empty = Paragraph::new("\n  No search results found.")
            .style(Style::default().bg(BG_OBSIDIAN).fg(TEXT_MUTED));
        f.render_widget(empty, area);
        return;
    }

    let card_h = 4u16;
    let visible = (area.height / card_h).max(1) as usize;
    let start = if selected >= visible {
        selected - visible + 1
    } else {
        0
    };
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
                    Style::default()
                        .fg(ACCENT_CRIMSON)
                        .add_modifier(Modifier::BOLD),
                ),
                Span::styled(
                    r.title.clone(),
                    Style::default()
                        .fg(TEXT_PRIMARY)
                        .add_modifier(Modifier::BOLD),
                ),
            ]),
            Line::from(Span::styled(
                if snip.is_empty() {
                    r.url.clone()
                } else {
                    format!("{}  —  {}", r.url, snip)
                },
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
    page: &PageData,
    scroll: usize,
    active_link: Option<usize>,
    find_query: &str,
    reader_mode: bool,
    area: Rect,
) {
    let kb = page.bytes as f64 / 1024.0;
    let cache_tag = if page.from_cache { "  │  CACHED" } else { "" };
    let meta = if page.status_code > 0 {
        format!(
            "  {}  │  HTTP {}  │  {:.1} KB  │  {:.0} ms  │  {} links{}",
            page.url,
            page.status_code,
            kb,
            page.elapsed_ms,
            page.links.len(),
            cache_tag
        )
    } else {
        format!("  {}  │  {} links", page.url, page.links.len())
    };

    let active_marker = active_link
        .and_then(|i| page.links.get(i))
        .map(|l| format!("[{}]", l.index));

    let mut rendered = Vec::new();
    rendered.push(Line::from(Span::styled(
        format!("  {}", page.title),
        Style::default()
            .fg(TEXT_PRIMARY)
            .add_modifier(Modifier::BOLD),
    )));
    rendered.push(Line::from(Span::styled(
        meta,
        Style::default().fg(TEXT_GREEN),
    )));
    let total_lines = page.lines.len().max(1);
    let pct = ((scroll + 1).min(total_lines) * 100) / total_lines;
    let pos_label = format!(" L{}/{} ({}%) ", (scroll + 1).min(total_lines), total_lines, pct);
    let rule_len = area
        .width
        .saturating_sub(4 + pos_label.len() as u16) as usize;
    rendered.push(Line::from(vec![
        Span::styled(
            "  ".to_string() + &"─".repeat(rule_len),
            Style::default().fg(BORDER_DIM),
        ),
        Span::styled(pos_label, Style::default().fg(TEXT_MUTED)),
    ]));

    let fq = find_query.to_lowercase();
    let pad = if reader_mode {
        "      "
    } else {
        "  "
    };
    let max_lines = area.height.saturating_sub(3) as usize;
    for pl in page.lines.iter().skip(scroll).take(max_lines.max(1)) {
        if reader_mode && matches!(pl.kind, LineKind::Image | LineKind::TableRow) {
            continue;
        }
        let hit = !fq.is_empty() && pl.text.to_lowercase().contains(&fq);
        let is_active_link = active_marker
            .as_ref()
            .map(|m| pl.text.contains(m.as_str()))
            .unwrap_or(false);

        let line = if hit {
            Line::from(Span::styled(
                format!("{}{}", pad, pl.text),
                Style::default()
                    .bg(Color::Rgb(85, 35, 35))
                    .fg(Color::White)
                    .add_modifier(Modifier::BOLD),
            ))
        } else if is_active_link {
            Line::from(Span::styled(
                format!("▸ {}", pl.text),
                Style::default()
                    .bg(BG_CARD_ACTIVE)
                    .fg(TEXT_CYAN)
                    .add_modifier(Modifier::BOLD),
            ))
        } else {
            match pl.kind {
                LineKind::Heading => Line::from(vec![
                    Span::styled(format!("{}▎ ", pad), Style::default().fg(ACCENT_CRIMSON)),
                    Span::styled(
                        pl.text.clone(),
                        Style::default()
                            .fg(Color::White)
                            .add_modifier(Modifier::BOLD),
                    ),
                ]),
                LineKind::SubHeading => Line::from(Span::styled(
                    format!("{}{}", pad, pl.text),
                    Style::default()
                        .fg(TEXT_CYAN)
                        .add_modifier(Modifier::BOLD),
                )),
                LineKind::Quote => Line::from(vec![
                    Span::styled(format!("{}│ ", pad), Style::default().fg(ACCENT_RED)),
                    Span::styled(
                        pl.text.clone(),
                        Style::default()
                            .fg(TEXT_MUTED)
                            .add_modifier(Modifier::ITALIC),
                    ),
                ]),
                LineKind::Code => Line::from(Span::styled(
                    format!("{}  {} ", pad, pl.text),
                    Style::default().bg(BG_CODE).fg(TEXT_GREEN),
                )),
                LineKind::ListItem => Line::from(Span::styled(
                    format!("{}{}", pad, pl.text),
                    Style::default().fg(TEXT_PRIMARY),
                )),
                LineKind::TableRow => Line::from(Span::styled(
                    format!("{}{}", pad, pl.text),
                    Style::default().fg(Color::Rgb(165, 210, 235)),
                )),
                LineKind::Image => Line::from(Span::styled(
                    format!("{}{}", pad, pl.text),
                    Style::default().fg(TEXT_AMBER),
                )),
                LineKind::Rule => Line::from(Span::styled(
                    pad.to_string() + &"─".repeat(area.width.saturating_sub(4).min(76) as usize),
                    Style::default().fg(BORDER_DIM),
                )),
                _ => Line::from(Span::styled(
                    format!("{}{}", pad, pl.text),
                    Style::default().fg(TEXT_PRIMARY),
                )),
            }
        };
        rendered.push(line);
    }

    let p = Paragraph::new(rendered)
        .style(Style::default().bg(BG_OBSIDIAN))
        .wrap(Wrap { trim: false });
    f.render_widget(p, area);
}

fn render_keybar(f: &mut Frame, _app: &App, area: Rect) {
    let keys = [
        ("Ctrl+L", "URL"),
        ("v", "Visual"),
        ("n/p", "Link"),
        ("l", "Links"),
        ("r", "Reader"),
        ("Ctrl+S", "Save"),
        ("Ctrl+P", "Play"),
        ("?", "Help"),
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
            format!("{} ", v),
            Style::default().bg(BG_CHROME).fg(TEXT_MUTED),
        ));
    }
    f.render_widget(
        Paragraph::new(Line::from(spans)).style(Style::default().bg(BG_CHROME)),
        area,
    );
}

fn render_status_bar(f: &mut Frame, app: &App, area: Rect) {
    let bg = if app.incognito { ACCENT_PURPLE } else { ACCENT_RED };
    let bar = Paragraph::new(Line::from(vec![
        Span::styled(" ● ", Style::default().bg(bg).fg(Color::White)),
        Span::styled(
            format!(" {} ", app.status),
            Style::default().bg(bg).fg(Color::White),
        ),
    ]))
    .style(Style::default().bg(bg));
    f.render_widget(bar, area);
}

fn render_modal(f: &mut Frame, title: &str, app: &App, area: Rect) {
    let rect = centered_rect(80, 74, area);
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
    let rect = centered_rect(68, 76, area);
    f.render_widget(Clear, rect);
    let lines = vec![
        Line::from(""),
        Line::from(Span::styled(
            "  Navigation",
            Style::default()
                .fg(ACCENT_CRIMSON)
                .add_modifier(Modifier::BOLD),
        )),
        Line::from("    Ctrl+L          Focus address / search bar (Ctrl+U clears)"),
        Line::from("    Enter           Navigate / follow active link or result"),
        Line::from("    n / p           Cycle next / previous link on page"),
        Line::from("    l               Open interactive Links picker modal"),
        Line::from("    Alt+Left/Right  Back / Forward"),
        Line::from("    Ctrl+R / F5     Reload / Force reload (bypass cache)"),
        Line::from("    Up/Down / j/k   Scroll or move selection"),
        Line::from("    g / G           Top / Bottom of page"),
        Line::from(""),
        Line::from(Span::styled(
            "  Browser Tools",
            Style::default()
                .fg(ACCENT_CRIMSON)
                .add_modifier(Modifier::BOLD),
        )),
        Line::from("    Ctrl+T / Ctrl+W New / Close tab"),
        Line::from("    Tab / Shift+Tab Next / Previous tab"),
        Line::from("    Ctrl+S          Save/download current page"),
        Line::from("    Ctrl+D          Toggle bookmark (SQLite)"),
        Line::from("    Ctrl+B / H / J  Bookmarks / History / Downloads"),
        Line::from("    Ctrl+K          Inspect stored cookies"),
        Line::from("    Ctrl+I          Toggle Incognito mode"),
        Line::from("    Ctrl+Y / Ctrl+O Copy URL / Open in system browser"),
        Line::from("    Ctrl+F          Find in page"),
        Line::from("    Ctrl+P          Play video/audio in terminal with sound"),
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

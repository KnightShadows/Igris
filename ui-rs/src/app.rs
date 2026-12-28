use crate::engine::{EngineClient, ListEntry, PageData, SearchResult, VisualFrame};

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Mode {
    Normal,
    AddressBar,
    Find,
    Bookmarks,
    History,
    Downloads,
    Cookies,
    Links,
    Help,
}

#[derive(Clone, Debug)]
pub enum TabContent {
    Home,
    Search(Vec<SearchResult>),
    Page(PageData),
    Error(String),
}

#[derive(Clone, Debug)]
pub struct Tab {
    pub title: String,
    pub address: String,
    pub content: TabContent,
    pub visual: Option<VisualFrame>,
    pub visual_sixel: Option<String>,
    pub visual_mode: bool,
    pub scroll: usize,
    pub selected: usize,
    pub active_link: Option<usize>,
    pub back_stack: Vec<String>,
    pub forward_stack: Vec<String>,
}

impl Tab {
    pub fn home() -> Self {
        Self {
            title: "New Tab".to_string(),
            address: String::new(),
            content: TabContent::Home,
            visual: None,
            visual_sixel: None,
            visual_mode: false,
            scroll: 0,
            selected: 0,
            active_link: None,
            back_stack: Vec::new(),
            forward_stack: Vec::new(),
        }
    }

    pub fn is_video_url(&self) -> bool {
        let low = self.address.to_lowercase();
        low.contains("youtube.com/watch")
            || low.contains("youtu.be/")
            || low.contains("youtube.com/shorts/")
            || low.ends_with(".mp4")
            || low.ends_with(".webm")
            || low.ends_with(".mkv")
            || low.ends_with(".mp3")
            || low.ends_with(".wav")
            || low.ends_with(".ogg")
    }
}

pub struct App {
    pub tabs: Vec<Tab>,
    pub active_tab: usize,
    pub mode: Mode,
    pub input: String,
    pub find_query: String,
    pub modal_items: Vec<ListEntry>,
    pub modal_selected: usize,
    pub status: String,
    pub engine_stats: String,
    pub incognito: bool,
    pub reader_mode: bool,
    pub show_bookmarks_bar: bool,
    pub viewport_width: i32,
    pub viewport_height: i32,
    pub should_quit: bool,
    pub pending_play_url: Option<String>,
}

impl App {
    pub fn new(engine_stats: String) -> Self {
        Self {
            tabs: vec![Tab::home()],
            active_tab: 0,
            mode: Mode::AddressBar,
            input: String::new(),
            find_query: String::new(),
            modal_items: Vec::new(),
            modal_selected: 0,
            status: "Ready  |  Enter URL or search query  |  v Visual View  |  ? Help".to_string(),
            engine_stats,
            incognito: false,
            reader_mode: false,
            show_bookmarks_bar: true,
            viewport_width: 96,
            viewport_height: 24,
            should_quit: false,
            pending_play_url: None,
        }
    }

    pub fn current(&self) -> &Tab {
        &self.tabs[self.active_tab]
    }

    pub fn current_mut(&mut self) -> &mut Tab {
        &mut self.tabs[self.active_tab]
    }

    pub fn new_tab(&mut self) {
        self.tabs.push(Tab::home());
        self.active_tab = self.tabs.len() - 1;
        self.input.clear();
        self.mode = Mode::AddressBar;
        self.status = "Opened new tab".to_string();
    }

    pub fn close_tab(&mut self) {
        if self.tabs.len() <= 1 {
            self.tabs[0] = Tab::home();
            self.input.clear();
            self.mode = Mode::AddressBar;
            self.status = "Reset last tab".to_string();
            return;
        }
        self.tabs.remove(self.active_tab);
        if self.active_tab >= self.tabs.len() {
            self.active_tab = self.tabs.len() - 1;
        }
        self.status = "Closed tab".to_string();
    }

    pub fn next_tab(&mut self) {
        if !self.tabs.is_empty() {
            self.active_tab = (self.active_tab + 1) % self.tabs.len();
        }
    }

    pub fn prev_tab(&mut self) {
        if !self.tabs.is_empty() {
            self.active_tab = (self.active_tab + self.tabs.len() - 1) % self.tabs.len();
        }
    }

    pub fn looks_like_url(s: &str) -> bool {
        let t = s.trim();
        if t.contains(' ') {
            return false;
        }
        t.starts_with("http://")
            || t.starts_with("https://")
            || (t.contains('.') && !t.starts_with('.'))
    }

    pub fn navigate_or_search(
        &mut self,
        engine: &mut EngineClient,
        raw: &str,
        push_history: bool,
        force_fresh: bool,
    ) {
        let query = raw.trim().to_string();
        if query.is_empty() {
            self.mode = Mode::Normal;
            return;
        }

        if push_history {
            let prev = self.current().address.clone();
            if !prev.is_empty() && prev != query {
                self.current_mut().back_stack.push(prev);
                self.current_mut().forward_stack.clear();
            }
        }

        if Self::looks_like_url(&query) {
            let url = if query.starts_with("http://") || query.starts_with("https://") {
                query
            } else {
                format!("https://{}", query)
            };
            self.status = format!("Loading {}...", url);
            let wrap = (self.viewport_width - 6).max(40);
            match engine.navigate(&url, wrap, force_fresh, self.incognito) {
                Ok(page) => {
                    let link_count = page.links.len();
                    let final_url = page.url.clone();
                    let title = page.title.clone();
                    let tab = self.current_mut();
                    tab.title = title;
                    tab.address = final_url.clone();
                    tab.content = TabContent::Page(page);
                    tab.visual = None;
                    tab.visual_sixel = None;
                    tab.visual_mode = false;
                    tab.scroll = 0;
                    tab.selected = 0;
                    tab.active_link = None;
                    self.status = if tab.is_video_url() {
                        "Media page ready  |  Ctrl+P: Play with sound  |  l: Links".to_string()
                    } else if link_count > 0 {
                        format!(
                            "Loaded {}  |  {} links (n/p cycle, l list, Enter open)",
                            final_url, link_count
                        )
                    } else {
                        format!("Loaded {}", final_url)
                    };
                }
                Err(e) => {
                    let tab = self.current_mut();
                    tab.title = "Error".to_string();
                    tab.address = url;
                    tab.content = TabContent::Error(e.clone());
                    tab.scroll = 0;
                    tab.active_link = None;
                    self.status = e;
                }
            }
        } else {
            self.status = format!("Searching DDG for \"{}\"...", query);
            match engine.search(&query) {
                Ok(results) => {
                    let count = results.len();
                    let tab = self.current_mut();
                    tab.title = format!("Search: {}", query);
                    tab.address = query.clone();
                    tab.content = TabContent::Search(results);
                    tab.scroll = 0;
                    tab.selected = 0;
                    tab.active_link = None;
                    self.status = format!(
                        "{} result(s) for \"{}\"  |  ↑/↓ Select  Enter Open",
                        count, query
                    );
                }
                Err(e) => {
                    let tab = self.current_mut();
                    tab.title = "Search Error".to_string();
                    tab.address = query;
                    tab.content = TabContent::Error(e.clone());
                    self.status = e;
                }
            }
        }

        self.engine_stats = format!("[{}]  {}", engine.mode_label(), engine.status());
        self.mode = Mode::Normal;
    }

    pub fn go_back(&mut self, engine: &mut EngineClient) {
        if let Some(prev) = self.current_mut().back_stack.pop() {
            let cur = self.current().address.clone();
            if !cur.is_empty() {
                self.current_mut().forward_stack.push(cur);
            }
            self.navigate_or_search(engine, &prev, false, false);
        } else {
            self.status = "No previous page in tab history".to_string();
        }
    }

    pub fn go_forward(&mut self, engine: &mut EngineClient) {
        if let Some(next) = self.current_mut().forward_stack.pop() {
            let cur = self.current().address.clone();
            if !cur.is_empty() {
                self.current_mut().back_stack.push(cur);
            }
            self.navigate_or_search(engine, &next, false, false);
        } else {
            self.status = "No forward page in tab history".to_string();
        }
    }

    pub fn cycle_link(&mut self, forward: bool) {
        let info = match &self.current().content {
            TabContent::Page(page) if !page.links.is_empty() => {
                let len = page.links.len();
                let next = match self.current().active_link {
                    None => {
                        if forward {
                            0
                        } else {
                            len - 1
                        }
                    }
                    Some(i) => {
                        if forward {
                            (i + 1) % len
                        } else {
                            (i + len - 1) % len
                        }
                    }
                };
                let link = &page.links[next];
                let marker = format!("[{}]", link.index);
                let line_pos = page
                    .lines
                    .iter()
                    .position(|pl| pl.text.contains(&marker));
                Some((next, link.index, link.text.clone(), link.url.clone(), line_pos))
            }
            _ => None,
        };
        if let Some((pos, idx, text, url, line_pos)) = info {
            let tab = self.current_mut();
            tab.active_link = Some(pos);
            if let Some(lp) = line_pos {
                tab.scroll = lp.saturating_sub(4);
            }
            let label = if text.trim().is_empty() { url.clone() } else { text };
            self.status = format!("Link [{}] {}  ->  {}  (Enter: Open)", idx, label, url);
        } else {
            self.status = "No links on this page".to_string();
        }
    }

    pub fn open_selected(&mut self, engine: &mut EngineClient) {
        let target = match &self.current().content {
            TabContent::Search(results) => results
                .get(self.current().selected)
                .map(|r| r.url.clone()),
            TabContent::Page(page) => self
                .current()
                .active_link
                .and_then(|i| page.links.get(i))
                .map(|l| l.url.clone()),
            _ => None,
        };
        if let Some(url) = target {
            self.navigate_or_search(engine, &url, true, false);
        }
    }

    pub fn open_modal(&mut self, engine: &mut EngineClient, mode: Mode) {
        let res = match mode {
            Mode::Bookmarks => engine.bookmarks(),
            Mode::History => engine.history(),
            Mode::Downloads => engine.downloads(),
            Mode::Cookies => engine.cookies(),
            Mode::Links => match &self.current().content {
                TabContent::Page(page) => Ok(page
                    .links
                    .iter()
                    .map(|l| ListEntry {
                        label: format!("[{}] {}", l.index, l.text),
                        target: l.url.clone(),
                    })
                    .collect()),
                TabContent::Search(results) => Ok(results
                    .iter()
                    .map(|r| ListEntry {
                        label: format!("[{}] {}", r.index, r.title),
                        target: r.url.clone(),
                    })
                    .collect()),
                _ => Ok(Vec::new()),
            },
            _ => Ok(Vec::new()),
        };
        match res {
            Ok(items) => {
                self.modal_items = items;
                self.modal_selected = 0;
                self.mode = mode;
            }
            Err(e) => {
                self.status = e;
            }
        }
    }

    pub fn toggle_visual_mode(&mut self, engine: &mut EngineClient) {
        if self.current().address.trim().is_empty() {
            self.status = "Open a website first, then press v for high-res Sixel visual view".to_string();
            return;
        }
        if self.current().visual_mode {
            self.current_mut().visual_mode = false;
            self.status = "Switched back to interactive text/link view".to_string();
            return;
        }
        if self.current().visual_sixel.is_some() || self.current().visual.is_some() {
            self.current_mut().visual_mode = true;
            self.status = "Visual View (Sixel HD)  |  v: text/links  |  Tab: switch tab  |  Ctrl+L: URL".to_string();
            return;
        }
        let url = self.current().address.clone();
        // Estimate crisp pixel resolution matching the viewport (~9px/col, ~18px/row capped at 960x540)
        let px_w = ((self.viewport_width - 2).max(40) * 9).min(960);
        let px_h = ((self.viewport_height - 7).max(12) * 18).min(540);
        if let Ok(sixel) = engine.render_sixel(&url, px_w, px_h) {
            let tab = self.current_mut();
            tab.visual_sixel = Some(sixel);
            tab.visual_mode = true;
            self.status = format!(
                "Visual View (Sixel HD ~{}x{})  |  v: text/links  |  Ctrl+L: URL  |  Tab: switch tab",
                px_w, px_h
            );
            return;
        }
        let cols = (self.viewport_width - 2).max(24);
        let rows = (self.viewport_height - 7).max(8);
        match engine.render_visual(&url, cols, rows) {
            Ok(frame) => {
                let (w, h) = (frame.width, frame.height);
                let tab = self.current_mut();
                tab.visual = Some(frame);
                tab.visual_mode = true;
                self.status = format!(
                    "Visual View ({}x{})  |  v: text/links  |  Ctrl+L: URL  |  Tab: switch tab",
                    w, h
                );
            }
            Err(e) => {
                self.status = format!("Visual render failed: {}", e);
            }
        }
    }

    pub fn request_play_current(&mut self) {
        let target = match &self.current().content {
            TabContent::Search(results) => results
                .get(self.current().selected)
                .map(|r| r.url.clone())
                .unwrap_or_else(|| self.current().address.clone()),
            TabContent::Page(page) => self
                .current()
                .active_link
                .and_then(|i| page.links.get(i))
                .map(|l| l.url.clone())
                .unwrap_or_else(|| self.current().address.clone()),
            _ => self.current().address.clone(),
        };
        if target.trim().is_empty() {
            self.status = "Nothing to play — open a video/audio URL first".to_string();
        } else {
            self.pending_play_url = Some(target);
        }
    }
}
